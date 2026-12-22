// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TextureAOBake.h"
#include "TextureAOOutput.h"
#include "VertexColorEditorInternal.h"

#include "EditorHost.h"
#include "Project.h"
#include "command/UndoOrigin.h"
#include "jobs/JobSystem.h"
#include "lighting/LightBakeCollector.h"
#include "lighting/LightBakeInternal.h"
#include "lighting/LightingTransforms.h"
#include "lighting/LightmapUvCheck.h"
#include "stb_image_write.h"
#include "subsystem/VertexColorSceneDetail.h"
#include "util/ContentHash.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <limits>

namespace jasperengine::editor::vertexcolor {

namespace {

    // One UV projection, reused along a scanline. A shared edge belongs to the first
    // triangle in index order. Interior overlaps are rejected before rasterization.
    struct AoProjection {
        double x, y, ux, uy, vx, vy, area;

        AoProjection(const std::vector<Vector2>& uv, const uint32_t* index, int size) {
            x = (double)uv[index[0]].x * size;
            y = (double)uv[index[0]].y * size;
            ux = (double)uv[index[1]].x * size - x;
            uy = (double)uv[index[1]].y * size - y;
            vx = (double)uv[index[2]].x * size - x;
            vy = (double)uv[index[2]].y * size - y;
            area = ux * vy - uy * vx;
        }

        bool weights(int i, int j, float& u, float& v) const {
            const double dx = i + 0.5 - x, dy = j + 0.5 - y;
            const double b = (dx * vy - dy * vx) / area;
            const double c = (ux * dy - uy * dx) / area;
            u = (float)b;
            v = (float)c;
            return std::min({1.0 - b - c, b, c}) >= -1e-9;
        }
    };

    // Rotate a stratified cosine-weighted disk per texel. The same seed and UVs
    // select the same directions regardless of the worker count or scheduling.
    std::vector<Vector3> aoDirections(int rays) {
        std::vector<Vector3> directions;
        directions.reserve((size_t)rays);
        for (int i = 0; i < rays; ++i) {
            const float r2 = ((float)i + 0.5f) / (float)rays;
            const double angle = 2.399963229728653 * i; // golden angle
            const float r = std::sqrt(r2);
            directions.emplace_back(r * (float)std::cos(angle), r * (float)std::sin(angle), std::sqrt(1.0f - r2));
        }
        return directions;
    }

    uint8_t aoTrace(const TextureAORequest& request, const lightbake::Occluders& tree, const std::vector<Vector3>& directions,
                    size_t pixel, const Vector3& point, const Vector3& face, const Vector3& normal) {
        Vector3 tangent, bitangent;
        lightbake::basis(normal, tangent, bitangent);
        const float turn = 6.28318530718f * lightbake::hashUnit01(request.seed, (int64_t)pixel);
        const float c = std::cos(turn), s = std::sin(turn);
        const Vector3 x = tangent * c + bitangent * s, y = bitangent * c - tangent * s;
        const float scale = std::max({std::fabs(point.x), std::fabs(point.y), std::fabs(point.z)});
        const float bias = std::max(1e-5f * std::min(request.distance, 1.0f), 4.0f * std::numeric_limits<float>::epsilon() * scale);
        const Vector3 origin = point + face * bias;
        int visible = 0, sampled = 0;
        for (const Vector3& d : directions) {
            const Vector3 ray = x * d.x + y * d.y + normal * d.z;
            // A smooth shading normal can send a sample into its own polygon.
            if (lightbake::dot(face, ray) <= 0.0f) continue;
            if (!tree.occluded(origin, ray * request.distance)) ++visible;
            ++sampled;
        }
        if (!sampled) return tree.occluded(origin, face * request.distance) ? 0 : 255;
        return (uint8_t)((255 * visible + sampled / 2) / sampled);
    }

    // Two distance sweeps grow into empty cells up to "padding" pixels in 8 directions.
    // Copy one nearest sample, keeping adjacent islands separate. Reuse the triangle
    // ownership buffer for distances so even a 4096-square output needs only 5 B/texel.
    void aoFill(std::vector<uint32_t>& owner, std::vector<uint8_t>& pixels, int size, int padding, TextureAOResult& result) {
        uint64_t sum = 0;
        int minimum = 255, maximum = 0;
        for (size_t i = 0; i < pixels.size(); ++i) {
            if (owner[i] == UINT32_MAX) {
                owner[i] = (uint32_t)padding + 1;
                continue;
            }
            owner[i] = 0;
            sum += pixels[i];
            minimum = std::min(minimum, (int)pixels[i]);
            maximum = std::max(maximum, (int)pixels[i]);
        }
        result.minimum = (float)minimum / 255.0f;
        result.maximum = (float)maximum / 255.0f;
        result.mean = (float)((double)sum / (255.0 * result.covered));
        if (!padding || result.covered == pixels.size()) return;
        for (int step : {1, -1}) {
            const int start = step > 0 ? 0 : size - 1;
            for (int y = start; y >= 0 && y < size; y += step) {
                for (int x = start; x >= 0 && x < size; x += step) {
                    const int i = y * size + x;
                    if (!owner[i]) continue;
                    auto copy = [&](int from) {
                        if (owner[from] + 1 < owner[i]) {
                            owner[i] = owner[from] + 1;
                            pixels[i] = pixels[from];
                        }
                    };
                    if (x != start) copy(i - step);
                    if (y != start) {
                        const int above = i - step * size;
                        copy(above);
                        if (x > 0) copy(above - 1);
                        if (x + 1 < size) copy(above + 1);
                    }
                    if (step < 0 && owner[i] <= (uint32_t)padding) ++result.padded;
                }
            }
        }
    }

    struct TextureAOJob {
        TextureAORequest request;
        TextureAOResult result;
        std::shared_ptr<LightBakeInput> input;
        std::string png;

        // Only the main thread touches these, before the snapshot and at commit.
        Project* project = nullptr;
        uint32_t sceneId = 0;
        Entity entity = NULL_ENTITY;
        Scene* scene = nullptr;
        std::filesystem::path projectPath;
        LightBakeCollector::TextureTarget target;
        uint64_t revision = 0;
        UndoOrigin origin;
        std::shared_ptr<TextureAOOutput> output;

        bool fail(const std::string& message) {
            result.ok = false;
            result.pixels.reset();
            result.error = message;
            return false;
        }

        bool cancelled() {
            if (!request.cancelled || !request.cancelled()) return false;
            result.cancelled = true;
            fail("Texture AO cancelled. Nothing was written.");
            return true;
        }

        bool prepare() {
            if (cancelled()) return false;
            if (request.size < 16 || request.size > 4096) return fail("Choose a texture size from 16 to 4096.");
            if (request.padding < 0 || request.padding > 64) return fail("Choose padding from 0 to 64 texels.");
            if (request.uvSet != 0 && request.uvSet != 1) return fail("Choose UV0 or UV1.");
            if (request.rays < 1 || request.rays > 4096) return fail("Choose 1 to 4096 rays per texel.");
            if (!(request.distance > 0) || !std::isfinite(request.distance)) return fail("Choose a positive, finite AO distance in world units.");
            if (!project) return fail("Open a project to bake texture AO.");
            if (!canPaint(project, sceneId, entity, &result.error)) return false;
            scene = detail::sceneOf(project, sceneId);
            vc::SceneTarget part;
            if (!vc::detail::resolveTarget(scene, entity, request.key, part)) return fail("Choose one loaded mesh part to bake texture AO.");
            target = {part.meshEntity, part.submesh, request.sceneScope, request.distance};
            if (target.sceneScope) {
                if (const char* refusal = LightBakeCollector::sceneAORefusal(*scene, target.mesh)) return fail(refusal);
            }
            if (!request.dryRun) {
                output = prepareTextureAOOutput(project, sceneId, entity, request, result.error);
                if (!output) return false;
            }
            projectPath = project->getProjectPath();
            origin = UndoOriginScope::current();
            lightingtransform::updateWorldValues(*scene);
            input = LightBakeCollector::collectOccluders(*scene, &target, &result.error);
            if (!input) return false;
            if (input->contributors.empty() || input->contributors.front().submeshes.empty() ||
                input->contributors.front().submeshes.front().indices.empty()) {
                return fail("Choose a loaded triangle mesh with readable positions and indices.");
            }
            if (request.done) revision = LightBakeCollector::occluderHash(*scene, &target, input.get());
            return !cancelled();
        }

        bool uvError(const std::string& reason) {
            std::string message = "UV" + std::to_string(request.uvSet) + " " + reason + ". ";
            if (!input->contributors.front().lightmapUVs.empty()) {
                message += request.uvSet == 0 ? "Try UV1 or unwrap UV0 into separate islands." :
                                               "Repack UV1 into separate islands inside [0,1] or use untiled UV0.";
            } else {
                message += "Use untiled UV0 without overlaps or generate UV1. Enable Contribute Baked Lighting on a built-in primitive "
                           "or Generate Lightmap UVs in model import settings.";
            }
            return fail(message);
        }

        bool validateUVs(const std::vector<Vector2>& uv, const std::vector<uint32_t>& indices) {
            // A shared vertex buffer can also contain unrelated primitives.
            for (uint32_t corner : indices) {
                if (corner >= uv.size()) return uvError("is missing on the selected mesh part");
                if (!std::isfinite(uv[corner].x) || !std::isfinite(uv[corner].y)) return uvError("contains non-finite coordinates");
            }
            std::vector<float> coords;
            coords.reserve(2 * uv.size());
            for (const Vector2& v : uv) {
                coords.push_back(v.x);
                coords.push_back(v.y);
            }
            const LightmapUvCheck check = checkLightmapUvs(coords, indices);
            if (check.problem == LightmapUvProblem::Missing) return uvError("is missing on the selected mesh part");
            if (check.problem == LightmapUvProblem::OutsideUnitSquare) {
                return uvError("triangle " + std::to_string(check.triangle) + " is outside [0,1]");
            }
            if (check.problem == LightmapUvProblem::Overlapping) {
                return uvError("triangles " + std::to_string(check.triangle) + " and " + std::to_string(check.other) + " overlap");
            }
            return true;
        }

        bool validateCasters() {
            for (const LightBakeContributor& caster : input->contributors) {
                if (cancelled()) return false;
                for (const Vector3& p : caster.positions) {
                    const Vector3 world = lightbake::transformPoint(caster.worldTransform, p);
                    if (!std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z)) {
                        return fail("Repair invalid mesh positions or transforms before baking texture AO.");
                    }
                }
                for (const LightBakeSubmesh& part : caster.submeshes) {
                    if (!part.alphaTexture) continue;
                    const auto& alphaUVs = part.alphaUsesUV1 ? caster.lightmapUVs : caster.uvs;
                    if (alphaUVs.empty()) continue;
                    // The cutout lookup turns these coordinates into integer pixel indices.
                    for (uint32_t corner : part.indices) {
                        const Vector2& uv = alphaUVs[corner];
                        if (!std::isfinite(uv.x * part.uvScale.x + part.uvOffset.x) ||
                            !std::isfinite(uv.y * part.uvScale.y + part.uvOffset.y)) {
                            return fail("Repair invalid base colour UVs on the alpha-tested mesh before baking texture AO.");
                        }
                    }
                }
            }
            return true;
        }

        bool rasterize(const LightBakeContributor& receiver, const std::vector<Vector2>& uv, std::vector<uint32_t>& owner) {
            const int size = request.size;
            const auto& indices = receiver.submeshes.front().indices;
            for (size_t k = 0; k + 2 < indices.size(); k += 3) {
                if ((k & 1023) == 0 && cancelled()) return false;
                const uint32_t* idx = indices.data() + k;
                const Vector3 a = lightbake::transformPoint(receiver.worldTransform, receiver.positions[idx[0]]);
                const Vector3 b = lightbake::transformPoint(receiver.worldTransform, receiver.positions[idx[1]]);
                const Vector3 c = lightbake::transformPoint(receiver.worldTransform, receiver.positions[idx[2]]);
                const float area = lightbake::length(lightbake::cross(b - a, c - a));
                if (!std::isfinite(area)) return fail("Repair invalid mesh positions or transforms before baking texture AO.");
                if (area == 0) continue;
                const AoProjection tri(uv, idx, size);
                if (std::fabs(tri.area) < 1e-12) {
                    return uvError("triangle " + std::to_string(k / 3) + " has no area");
                }
                const int x0 = (int)std::ceil(tri.x + std::min({0.0, tri.ux, tri.vx}) - 0.5);
                const int x1 = (int)std::floor(tri.x + std::max({0.0, tri.ux, tri.vx}) - 0.5);
                const int y0 = (int)std::ceil(tri.y + std::min({0.0, tri.uy, tri.vy}) - 0.5);
                const int y1 = (int)std::floor(tri.y + std::max({0.0, tri.uy, tri.vy}) - 0.5);
                for (int y = y0; y <= y1; ++y) {
                    for (int x = x0; x <= x1; ++x) {
                        uint32_t& cell = owner[y * size + x];
                        float u, v;
                        if (cell == UINT32_MAX && tri.weights(x, y, u, v)) {
                            cell = (uint32_t)k;
                            ++result.covered;
                        }
                    }
                }
            }
            return result.covered || fail("No texel centres are covered. Increase the resolution or repack the UVs.");
        }

        bool trace(std::vector<uint8_t>& pixels) {
            const LightBakeContributor& receiver = input->contributors.front();
            const auto& uv = request.uvSet ? receiver.lightmapUVs : receiver.uvs;
            const auto& indices = receiver.submeshes.front().indices;
            if (!validateCasters() || !validateUVs(uv, indices) || cancelled()) return false;
            std::vector<uint32_t> owner(pixels.size(), UINT32_MAX);
            if (!rasterize(receiver, uv, owner) || cancelled()) return false;
            if (request.progress) request.progress(0.05f);
            if (cancelled()) return false;

            lightbake::Occluders tree;
            tree.build(*input, true);
            if (cancelled()) return false;
            const std::vector<Vector3> directions = aoDirections(request.rays);
            const float* m = receiver.worldTransform;
            // The cofactor matrix, signed by the determinant, is proportional to the
            // inverse transpose even under non-uniform scale and reflections.
            const Vector3 a(m[0], m[1], m[2]), b(m[4], m[5], m[6]), c(m[8], m[9], m[10]);
            const Vector3 nx = lightbake::cross(b, c), ny = lightbake::cross(c, a), nz = lightbake::cross(a, b);
            const float sign = lightbake::dot(a, nx) < 0 ? -1.0f : 1.0f;
            auto normalAt = [&](uint32_t i, const Vector3& fallback) {
                if (receiver.normals.empty()) return fallback;
                const Vector3& n = receiver.normals[i];
                return lightbake::normalizeOr((nx * n.x + ny * n.y + nz * n.z) * sign, fallback);
            };

            // Small work units bound cancellation latency even at the maximum ray
            // count. Only the controlling worker calls the client's progress callback.
            jobs::ParallelForOptions options;
            options.lane = jobs::Lane::Background;
            if (request.cancelled) options.stop = &request.cancelled;
            const int size = request.size;
            const int span = std::clamp(32768 / request.rays, 8, 128);
            const int across = (size + span - 1) / span;
            const int units = across * size;
            const int batch = std::max(64, (units + 99) / 100);
            for (int first = 0; first < units; first += batch) {
                const int count = std::min(units - first, batch);
                const bool finished = jobs::parallelFor((size_t)count, [&](size_t unit) {
                    const int row = (first + (int)unit) / across;
                    const int begin = (first + (int)unit) % across * span;
                    const int end = std::min(begin + span, size);
                    for (int x = begin; x < end;) {
                        const uint32_t k = owner[row * size + x];
                        if (k == UINT32_MAX) {
                            ++x;
                            continue;
                        }
                        const uint32_t* idx = indices.data() + k;
                        const AoProjection tri(uv, idx, size);
                        const Vector3 p = lightbake::transformPoint(m, receiver.positions[idx[0]]);
                        const Vector3 du = lightbake::transformPoint(m, receiver.positions[idx[1]]) - p;
                        const Vector3 dv = lightbake::transformPoint(m, receiver.positions[idx[2]]) - p;
                        Vector3 face = lightbake::normalizeOr(lightbake::cross(du, dv) * sign, Vector3(0, 1, 0));
                        const Vector3 n0 = normalAt(idx[0], face), n1 = normalAt(idx[1], face), n2 = normalAt(idx[2], face);
                        if (lightbake::dot(face, n0 + n1 + n2) < 0) face = -face;
                        do {
                            float u, v;
                            tri.weights(x, row, u, v);
                            const Vector3 normal = lightbake::normalizeOr(n0 * (1.0f - u - v) + n1 * u + n2 * v, face);
                            const int i = row * size + x;
                            pixels[i] = aoTrace(request, tree, directions, (size_t)i, p + du * u + dv * v, face, normal);
                            ++x;
                        } while (x < end && owner[row * size + x] == k);
                    }
                }, options);
                if (!finished) {
                    result.cancelled = true;
                    return fail("Texture AO cancelled. Nothing was written.");
                }
                if (cancelled()) return false;
                if (request.progress) request.progress(0.1f + 0.85f * (float)(first + count) / (float)units);
            }
            aoFill(owner, pixels, size, request.padding, result);
            return !cancelled();
        }

        void compute() {
            try {
                if (cancelled()) return;
                if (request.progress) request.progress(0.0f);
                const int size = request.size;
                auto pixels = std::make_shared<std::vector<uint8_t>>((size_t)size * size, 255);
                if (!trace(*pixels)) return;
                input.reset();
                const uint64_t hash = hashContent64(pixels->data(), pixels->size(), (uint64_t)size);
                for (int shift = 60; shift >= 0; shift -= 4) result.hash += "0123456789abcdef"[(hash >> shift) & 15];
                if (!request.expectedHash.empty() && request.expectedHash != result.hash) {
                    result.stale = true;
                    fail("Texture AO hash has changed. Preview again before applying.");
                    return;
                }
                if (!request.dryRun) {
                    auto append = [](void* context, void* bytes, int count) {
                        static_cast<std::string*>(context)->append(static_cast<const char*>(bytes), (size_t)count);
                    };
                    if (!stbi_write_png_to_func(append, &png, size, size, 1, pixels->data(), size)) {
                        fail("Could not encode the AO texture as PNG.");
                        return;
                    }
                }
                result.pixels = std::move(pixels);
                result.ok = true;
                if (request.progress) request.progress(1.0f);
            } catch (const std::exception& e) {
                fail(std::string("Texture AO failed. ") + e.what());
            }
        }

        void finish() {
            if (!result.ok || cancelled()) return;
            if (request.done) {
                vc::SceneTarget part;
                if (projectPath != project->getProjectPath() || scene != detail::sceneOf(project, sceneId) ||
                    !canPaint(project, sceneId, entity, nullptr) || !vc::detail::resolveTarget(scene, entity, request.key, part) ||
                    part.meshEntity != target.mesh || part.submesh != target.submesh ||
                    (target.sceneScope && LightBakeCollector::sceneAORefusal(*scene, target.mesh))) {
                    result.stale = true;
                    fail("The texture AO target changed. Select the mesh again and retry.");
                    return;
                }
                lightingtransform::updateWorldValues(*scene);
                if (revision != LightBakeCollector::occluderHash(*scene, &target)) {
                    result.stale = true;
                    fail("The geometry, transforms or occluders changed during texture AO. Preview again.");
                    return;
                }
            }
            if (request.dryRun || cancelled()) return;
            UndoOriginScope attribution(origin);
            std::string error;
            if (!commitTextureAOOutput(project, sceneId, entity, request, *output, png, error)) {
                if (!cancelled()) fail(error);
                return;
            }
            result.assigned = request.assign;
        }
    };

}

TextureAOResult bakeTextureAO(Project* project, uint32_t sceneId, Entity entity, const TextureAORequest& request) {
    auto job = std::make_shared<TextureAOJob>();
    job->project = project;
    job->sceneId = sceneId;
    job->entity = entity;
    job->request = request;
    if (!job->prepare()) return job->result;
    if (!request.done) {
        job->compute();
        job->finish();
        return job->result;
    }

    jobs::SubmitOptions options;
    options.name = "bake-texture-ao";
    options.lane = jobs::Lane::Background;
    jobs::submit([job]() {
        job->compute();
        getEditorHost().enqueueMainThreadTask([job]() {
            job->finish();
            job->request.done(job->result);
        });
    }, options);
    TextureAOResult queued;
    queued.ok = true;
    queued.async = true;
    return queued;
}

}
