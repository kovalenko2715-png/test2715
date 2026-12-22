// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxReport.h"

#include "Project.h"
#include "VfxChecks.h"
#include "VisualEffectDocument.h"
#include "particles/ParticleEffect.h"
#include "particles/ParticleEffectChecks.h"
#include "players/ModuleUsage.h"
#include "vfx/VfxBaked.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxEffectAsset.h"
#include "vfx/VfxLayerFields.h"
#include "util/FileUtils.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    using VfxrJson = qa::Json;

    // the analytic grid over the framed view, as the particle checks' (ParticleEffectPreview::GRID)
    constexpr int kVfxrGrid = 64;
    // the timeline's samples (R95: about 32)
    constexpr int kVfxrTimelineSamples = 32;
    // the samples a Particles layer's count curve is read at, besides its bursts
    constexpr int kVfxrCountSamples = 128;

    double vfxrRound3(double value) {
        return std::round(value * 1000.0) / 1000.0;
    }

    double vfxrRound2(double value) {
        return std::round(value * 100.0) / 100.0;
    }

    VfxrJson vfxrTimeJson(double t) {
        return std::isinf(t) ? VfxrJson(nullptr) : VfxrJson(vfxrRound3(t));
    }

    VfxrJson vfxrBoundsJson(const vfx::VfxBounds& b) {
        if (b.empty) return VfxrJson(nullptr);
        return {{"min", {vfxrRound3(b.min.x), vfxrRound3(b.min.y), vfxrRound3(b.min.z)}},
                {"max", {vfxrRound3(b.max.x), vfxrRound3(b.max.y), vfxrRound3(b.max.z)}}};
    }

    uint64_t vfxrFnv(const void* data, size_t bytes, uint64_t h) {
        const unsigned char* p = (const unsigned char*)data;
        for (size_t i = 0; i < bytes; i++) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
        return h;
    }

    std::string vfxrHashText(uint64_t h) {
        char text[24];
        std::snprintf(text, sizeof(text), "%016llx", (unsigned long long)h);
        return text;
    }

    double vfxrMid(const particles::MinMaxCurve& curve) {
        float lo = 0.0f, hi = 0.0f;
        curve.range(lo, hi);
        return 0.5 * ((double)lo + (double)hi);
    }

    // Costs a frame of a Visual Effect's own work. No row of docs/perf/vfx.md is recorded yet (R54),
    // so these are assumed, and say so; Particles layers cost what the particle checks' bench table
    // says (docs/perf/particles.md). Mobile and web: twice desktop's, the particle table's ratio.
    struct VfxrBenchRow {
        const char* platform;
        double layerEvalUs;     // evaluate() per layer, every frame
        double ribbonVertexUs;  // buildRibbonFrame per vertex of a live Ribbon
        double drawPrepUs;      // preparing one draw
        const char* basis;
    };

    const VfxrBenchRow& vfxrBenchRow(const std::string& platform) {
        static const VfxrBenchRow rows[] = {
            {"desktop", 0.6, 0.004, 1.5, "assumed: no Visual Effect row is recorded in docs/perf/vfx.md yet (R54); Particles layers: docs/perf/particles.md"},
            {"web", 1.2, 0.008, 3.0, "assumed: twice desktop's assumed row (no Visual Effect row is recorded yet); Particles layers: docs/perf/particles.md"},
            {"mobile", 1.2, 0.008, 3.0, "assumed: twice desktop's assumed row (no Visual Effect row is recorded yet); Particles layers: docs/perf/particles.md"},
        };
        for (const VfxrBenchRow& row : rows) {
            if (platform == row.platform) return row;
        }
        return rows[2];
    }

    // ---------------------------------------------------------------- particles, analytic

    // the share of particles of lifetime uniform in [lo, hi] still alive at age a
    double vfxrSurvival(double a, double lo, double hi) {
        if (a < 0.0) return 0.0;
        if (a <= lo) return 1.0;
        if (a >= hi) return 0.0;
        return (hi - a) / (hi - lo);
    }

    // the integral of vfxrSurvival over ages [a0, a1]
    double vfxrSurvivalIntegral(double a0, double a1, double lo, double hi) {
        if (a1 <= a0) return 0.0;
        double total = 0.0;
        const double flatEnd = std::min(a1, lo);
        if (flatEnd > a0) total += flatEnd - a0;
        if (hi > lo) {
            const double x0 = std::max(a0, lo), x1 = std::min(a1, hi);
            if (x1 > x0) total += ((hi - x0) * (hi - x0) - (hi - x1) * (hi - x1)) / (2.0 * (hi - lo));
        }
        return total;
    }

    // What a Particles layer's root emitter holds, read once
    struct VfxrEmitterModel {
        bool emits = false;
        bool forever = false;       // loops with no layer duration
        double delay = 0.0;         // the start delay's middle
        double duration = 0.0;      // its emission's length (one loop)
        double rate = 0.0;          // per second, the middle of Rate over Time
        double lifeLo = 0.0, lifeHi = 0.0;
        struct Burst {
            double time;
            double count;
            int cycles;             // 0: once per loop for ever
            double interval;
        };
        std::vector<Burst> bursts;
        double size = 0.0;          // a particle's side, the middle of Start Size
        double reach = 0.0;         // how far from the emitter its particles go
    };

    VfxrEmitterModel vfxrEmitterModel(const particles::ParticleEffectDocument& d) {
        VfxrEmitterModel m;
        float lo = 0.0f, hi = 0.0f;
        d.main.startLifetime.range(lo, hi);
        m.lifeLo = std::max(0.0, (double)std::min(lo, hi));
        m.lifeHi = std::max(0.0, (double)std::max(lo, hi));
        m.delay = std::max(0.0, vfxrMid(d.startDelay));
        m.duration = std::max(0.0, (double)d.duration);
        m.forever = d.looping;
        m.emits = d.emission.present && d.emission.enabled && m.lifeHi > 0.0;
        if (m.emits) {
            m.rate = std::max(0.0, vfxrMid(d.emission.rateOverTime));
            for (const particles::Burst& burst : d.emission.bursts) {
                const double count = std::max(0.0, vfxrMid(burst.count)) * std::clamp((double)burst.probability, 0.0, 1.0);
                if (count <= 0.0) continue;
                m.bursts.push_back({(double)burst.time, count, std::max(0, burst.cycles), std::max(0.0001, (double)burst.interval)});
            }
        }
        double size = vfxrMid(d.main.startSize);
        if (d.main.startSize3D) size = std::max(size, vfxrMid(d.main.startSizeY));
        m.size = std::max(0.0, size);
        float speedLo = 0.0f, speedHi = 0.0f;
        d.main.startSpeed.range(speedLo, speedHi);
        double reach = std::max((double)std::fabs(speedLo), (double)std::fabs(speedHi)) * m.lifeHi * 0.6;
        if (d.shape.present && d.shape.enabled) {
            const double scale = std::max({(double)std::fabs(d.shape.scale.x), (double)std::fabs(d.shape.scale.y), (double)std::fabs(d.shape.scale.z)});
            reach = std::max(reach, (double)d.shape.radius * scale);
        }
        m.reach = std::clamp(std::max(reach, m.size), 0.05, 50.0);
        return m;
    }

    // the expected live count at emitter time tau (seconds since the layer started), uncapped
    double vfxrParticleCount(const VfxrEmitterModel& m, double tau) {
        if (!m.emits || tau < m.delay) return 0.0;
        const double emitEnd = m.forever ? std::numeric_limits<double>::infinity() : m.delay + m.duration;
        double n = 0.0;
        if (m.rate > 0.0) {
            const double s1 = std::min(tau, emitEnd), s0 = std::max(m.delay, tau - m.lifeHi);
            if (s1 > s0) n += m.rate * vfxrSurvivalIntegral(tau - s1, tau - s0, m.lifeLo, m.lifeHi);
        }
        const double period = m.duration > 0.0 ? m.duration : 1.0;
        for (const VfxrEmitterModel::Burst& burst : m.bursts) {
            const int cycles = burst.cycles > 0 ? std::min(burst.cycles, 256) : 256;
            for (int c = 0; c < cycles; c++) {
                const double local = burst.time + burst.interval * (double)c;
                if (local > m.duration) break;
                if (!m.forever) {
                    n += burst.count * vfxrSurvival(tau - (m.delay + local), m.lifeLo, m.lifeHi);
                    continue;
                }
                // a looping emitter fires each loop: the loops whose burst is still alive at tau
                const double first = std::ceil((tau - m.lifeHi - m.delay - local) / period);
                const double last = std::floor((tau - m.delay - local) / period);
                for (double k = std::max(0.0, first); k <= last && k - std::max(0.0, first) < 1000.0; k += 1.0) {
                    n += burst.count * vfxrSurvival(tau - (m.delay + local + k * period), m.lifeLo, m.lifeHi);
                }
            }
        }
        return n;
    }

    // ---------------------------------------------------------------- the view the estimates frame

    struct VfxrView {
        Vector3 right = Vector3(1.0f, 0.0f, 0.0f);
        Vector3 up = Vector3(0.0f, 1.0f, 0.0f);
        double x0 = 0.0, y0 = 0.0, side = 1.0;
    };

    struct VfxrRect {
        double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    };

    VfxrRect vfxrProject(const VfxrView& view, const vfx::VfxBounds& box) {
        VfxrRect r;
        bool first = true;
        for (int corner = 0; corner < 8; corner++) {
            const Vector3 p((corner & 1) ? box.max.x : box.min.x, (corner & 2) ? box.max.y : box.min.y, (corner & 4) ? box.max.z : box.min.z);
            const double x = p.dotProduct(view.right), y = p.dotProduct(view.up);
            if (first) {
                r = {x, y, x, y};
                first = false;
            }
            r.x0 = std::min(r.x0, x);
            r.y0 = std::min(r.y0, y);
            r.x1 = std::max(r.x1, x);
            r.y1 = std::max(r.y1, y);
        }
        return r;
    }

    // the preview camera's direction (R9), framing the run's bounds once with 10% around (R93)
    VfxrView vfxrViewOf(const vfx::VfxDocument& doc, const vfx::VfxBounds& run) {
        VfxrView view;
        const double yaw = (double)doc.preview.camera.yaw * 3.14159265358979323846 / 180.0;
        const double pitch = (double)doc.preview.camera.pitch * 3.14159265358979323846 / 180.0;
        const Vector3 forward((float)(-std::cos(pitch) * std::sin(yaw)), (float)(-std::sin(pitch)), (float)(-std::cos(pitch) * std::cos(yaw)));
        Vector3 right = forward.crossProduct(Vector3(0.0f, 1.0f, 0.0f));
        if (right.dotProduct(right) < 1e-8f) right = Vector3(1.0f, 0.0f, 0.0f);
        view.right = right.normalized();
        view.up = view.right.crossProduct(forward).normalized();
        vfx::VfxBounds box = run;
        if (box.empty) {
            box.add(Vector3(-1.0f, -1.0f, -1.0f));
            box.add(Vector3(1.0f, 1.0f, 1.0f));
        }
        const VfxrRect r = vfxrProject(view, box);
        view.side = std::max({r.x1 - r.x0, r.y1 - r.y0, 0.5}) * 1.1;
        view.x0 = 0.5 * (r.x0 + r.x1) - 0.5 * view.side;
        view.y0 = 0.5 * (r.y0 + r.y1) - 0.5 * view.side;
        return view;
    }

    // adds `layers` over a rectangle of grid cells (fractional cover at its edges)
    void vfxrSplat(std::vector<double>& grid, double gx0, double gy0, double gx1, double gy1, double layers) {
        const int x0 = std::max(0, (int)std::floor(gx0)), x1 = std::min(kVfxrGrid - 1, (int)std::floor(gx1));
        const int y0 = std::max(0, (int)std::floor(gy0)), y1 = std::min(kVfxrGrid - 1, (int)std::floor(gy1));
        for (int y = y0; y <= y1; y++) {
            const double oy = std::min((double)y + 1.0, gy1) - std::max((double)y, gy0);
            if (oy <= 0.0) continue;
            for (int x = x0; x <= x1; x++) {
                const double ox = std::min((double)x + 1.0, gx1) - std::max((double)x, gx0);
                if (ox <= 0.0) continue;
                grid[(size_t)y * kVfxrGrid + (size_t)x] += ox * oy * layers;
            }
        }
    }

    // ---------------------------------------------------------------- per layer, per sample

    // what a layer draws at one sample, for the grid
    struct VfxrLayerAt {
        bool live = false;
        vfx::VfxBounds box;         // world
        double depth = 0.0;         // layers where it covers
        double fill = 1.0;          // the share of its box's projection it covers
        double area = 0.0;          // world area it draws (Ribbon strip, Particles' billboards); 0: use fill
        bool spread = false;        // Particles: `area` spread evenly over the box (may stack above 1)
        bool screenCentre = false;  // Screen-space Lettering: the middle of the view
        double particles = 0.0;
    };

    // a Mesh shape's covered share of its box and the layers it stacks (closed shapes draw both faces)
    void vfxrMeshCover(const vfx::CompiledLayer& layer, double& depth, double& fill) {
        const double quarterPi = 0.78539816339744830962;
        switch (layer.mesh.params.shape) {
            case vfx::MeshShape::Ring: {
                const double inner = std::clamp((double)layer.mesh.params.innerRadius, 0.0, 0.99);
                depth = 1.0;
                fill = quarterPi * (1.0 - inner * inner);
                return;
            }
            case vfx::MeshShape::Disc: depth = 1.0; fill = quarterPi; return;
            case vfx::MeshShape::Plane: depth = 1.0; fill = 1.0; return;
            case vfx::MeshShape::Cylinder: depth = 2.0; fill = 0.8; return;
            case vfx::MeshShape::Sphere:
            case vfx::MeshShape::Dome: depth = 2.0; fill = quarterPi; return;
            case vfx::MeshShape::Torus: depth = 2.0; fill = 0.5; return;
            case vfx::MeshShape::Spikes:
            case vfx::MeshShape::SpikeBurst: depth = 1.0; fill = 0.25; return;
        }
        depth = 1.0;
        fill = quarterPi;
    }

    // R50's draws of a layer while it is live (Screen and Overlay layers share the screen pass)
    uint32_t vfxrDrawCalls(const vfx::CompiledLayer& layer, uint32_t emitters) {
        switch (layer.type) {
            case vfx::LayerType::Ribbon: return layer.ribbon.stripIndex >= 0 ? 1u : 0u;
            case vfx::LayerType::Particles: return std::max(1u, emitters);
            case vfx::LayerType::Mesh:
            case vfx::LayerType::Lettering:
            case vfx::LayerType::Media:
            case vfx::LayerType::Occluder: return 1u;
            case vfx::LayerType::Screen:
            case vfx::LayerType::Overlay:
            case vfx::LayerType::Count: return 0u;
        }
        return 0u;
    }

    std::vector<std::string> vfxrTextures(const vfx::VfxDocument& doc, const vfx::CompiledLayer& layer, const particles::ParticleEffectDocument* emitter) {
        std::vector<std::string> out;
        const vfx::Layer* source = doc.layers.find(layer.id);
        if (layer.hasSurface()) {
            const vfx::SurfaceParams& s = layer.surface.params;
            if (s.pattern != vfx::PatternKind::None) {
                const std::string pattern = source ? vfx::tokenOf(*source, "pattern") : std::string();
                const std::string name = s.pattern == vfx::PatternKind::Texture && source ? vfx::tokenOf(*source, "patternTexture") : "pattern:" + pattern;
                out.push_back(name);
                if (s.distortion > 0.0f) out.push_back("distortion:" + pattern);
            }
            out.push_back("ramp");
            if (s.softIntersection > 0.0f) out.push_back("scene_depth");
        } else if (layer.type == vfx::LayerType::Media) {
            out.push_back(source ? vfx::tokenOf(*source, "source") : std::string("source"));
        } else if (layer.type == vfx::LayerType::Lettering) {
            out.push_back(source ? vfx::tokenOf(*source, "title") : std::string("title"));
        } else if (layer.type == vfx::LayerType::Particles) {
            out.push_back(emitter && !emitter->renderer.texture.empty() ? emitter->renderer.texture : std::string("untextured"));
        } else if (layer.type == vfx::LayerType::Overlay && layer.overlay.params.kind == vfx::OverlayKind::ImpactFrame) {
            out.push_back("frame_copy");
        }
        return out;
    }

}

// ---------------------------------------------------------------- the source, rounds, request

namespace {
    vfxedit::VfxPreviewSource*& vfxrRegisteredSource() {
        static vfxedit::VfxPreviewSource* source = nullptr;
        return source;
    }
}

void vfxedit::setVfxPreviewSource(VfxPreviewSource* source) {
    vfxrRegisteredSource() = source;
}

vfxedit::VfxPreviewSource* vfxedit::vfxPreviewSource() {
    return vfxrRegisteredSource();
}

qa::FailRounds& vfxedit::vfxFailRounds() {
    static qa::FailRounds rounds;
    return rounds;
}

std::string vfxedit::validateVfxRequest(const VfxPreviewRequest& request) {
    if (request.frames < 0 || request.frames > VfxPreviewRequest::MAX_FRAMES)
        return "frames is 0 to " + std::to_string(VfxPreviewRequest::MAX_FRAMES) + " (0: the report only).";
    if ((int)request.times.size() > VfxPreviewRequest::MAX_FRAMES)
        return "times holds at most " + std::to_string(VfxPreviewRequest::MAX_FRAMES) + " times.";
    for (double t : request.times) {
        if (!std::isfinite(t) || t < 0.0) return "times are seconds of the clip, 0 or more.";
    }
    if (request.platform != "desktop" && request.platform != "web" && request.platform != "mobile")
        return "platform is desktop, web or mobile.";
    if (!request.failOn.empty() && request.failOn != "fail" && request.failOn != "warn") return "fail_on is fail or warn.";
    if (!request.hasDocument && request.path.empty()) return "Give the path of a .vfx.";
    return std::string();
}

std::vector<double> vfxedit::resolveVfxTimes(const VfxPreviewRequest& request, double runSeconds) {
    if (!request.times.empty()) return request.times;
    std::vector<double> times;
    const int frames = std::clamp(request.frames, 0, VfxPreviewRequest::MAX_FRAMES);
    for (int k = 0; k < frames; k++) times.push_back(vfxrRound3(runSeconds * ((double)k + 0.5) / (double)frames));
    return times;
}

namespace {

    bool vfxrAssetExists(Project* project, const std::string& path) {
        std::error_code ec;
        const fs::path given = FileUtils::pathFromUtf8(path);
        if (given.is_absolute()) return fs::exists(given, ec);
        return fs::exists(project->resolveAssetPath(given), ec) || fs::exists(project->getProjectPath() / given, ec);
    }

    void vfxrFindMissingAssets(Project* project, const vfx::VfxDocument& doc, std::vector<vfxedit::VfxMissingAsset>& out) {
        for (const vfx::Layer* layer : vfx::orderedLayers(doc)) {
            if (!layer->known()) continue;
            for (const vfx::FieldDesc& field : vfx::fieldsOf(layer->type)) {
                if (field.type != vfx::FieldType::Asset || !vfx::isVisible(*layer, field)) continue;
                const std::string& path = vfx::tokenOf(*layer, field.key);
                if (!path.empty() && !vfxrAssetExists(project, path)) out.push_back({layer->id, field.key, path, std::string()});
            }
            if (layer->type == vfx::LayerType::Particles && !layer->effect.empty() && !vfxrAssetExists(project, layer->effect))
                out.push_back({layer->id, "effect", layer->effect, std::string()});
        }
        for (const auto& entry : doc.markers) {
            if (!entry.value.sound.empty() && !vfxrAssetExists(project, entry.value.sound))
                out.push_back({std::string(), "sound", entry.value.sound, entry.id});
        }
    }

    // the Baked index beside the effect (<name>.vfxbake.json)
    void vfxrFindBake(Project* project, const fs::path& effect, vfxedit::VfxBakeInfo& bake) {
        std::error_code ec;
        const fs::path index = effect.parent_path() / (effect.stem().string() + vfx::VFX_BAKE_JSON_SUFFIX);
        if (!fs::is_regular_file(index, ec)) return;
        bake.exists = true;
        bake.path = project ? project->normalizeToProjectRelative(index).generic_string() : index.generic_string();
        std::ifstream in(index, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        vfx::BakedSheet sheet;
        if (!vfx::readBakedSheet(text, sheet, &bake.error)) {
            bake.readable = false;
            return;
        }
        bake.width = sheet.width;
        bake.height = sheet.height;
        bake.frames = sheet.frameCount();
        bake.recipe = sheet.recipe;
        const fs::file_time_type indexTime = fs::last_write_time(index, ec);
        if (ec) return;
        const fs::file_time_type effectTime = fs::last_write_time(effect, ec);
        if (!ec) bake.olderThanDocument = indexTime < effectTime;
    }

}

namespace {

    // R38: the player modules the project's export ships at least (ModuleUsage: what a Compile build
    // switches on; a prebuilt variant has as many or more), read again when the project's files or
    // its Strip Engine Code changed
    std::vector<std::string> vfxrProjectModules(Project* project) {
        struct Cache {
            Project* project = nullptr;
            uint64_t version = 0;
            bool strip = true;
            bool valid = false;
            std::vector<std::string> modules;
        };
        static Cache cache;
        const uint64_t version = project->getAssetIndex().getVersion();
        if (!cache.valid || cache.project != project || cache.version != version || cache.strip != project->isStripEngineCode()) {
            cache.project = project;
            cache.version = version;
            cache.strip = project->isStripEngineCode();
            cache.modules = ModuleUsageDetector::analyze(ModuleUsageDetector::collect(project)).list();
            cache.valid = true;
        }
        return cache.modules;
    }

}

bool vfxedit::buildVfxRunInputs(Project* project, const VfxPreviewRequest& request, VfxRunInputs& out, std::string& error) {
    error = validateVfxRequest(request);
    if (!error.empty()) return false;
    out = VfxRunInputs();
    fs::path absolute;
    if (!request.path.empty()) {
        absolute = FileUtils::pathFromUtf8(request.path);
        if (absolute.is_relative() && project) {
            std::error_code ec;
            const fs::path fromProject = project->getProjectPath() / absolute;
            absolute = fs::exists(fromProject, ec) ? fromProject : project->resolveAssetPath(absolute);
        }
        absolute = absolute.lexically_normal();
        out.path = project ? project->normalizeToProjectRelative(absolute).generic_string() : request.path;
    }
    if (request.hasDocument) {
        out.document = request.document;
    } else if (const std::shared_ptr<VisualEffectDocument> openDocument = VisualEffectDocuments::find(absolute)) {
        out.document = openDocument->doc();
    } else {
        std::ifstream in(absolute, std::ios::binary);
        if (!in) {
            error = "No Visual Effect at " + request.path + ": give a .vfx path (project- or assets-relative).";
            return false;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<vfx::Issue> readIssues;
        if (!vfx::VfxCodec::read(text, out.document, readIssues)) {
            std::string reason;
            for (const vfx::Issue& issue : readIssues) {
                if (issue.error) reason += (reason.empty() ? "" : "; ") + (issue.path.empty() ? issue.message : issue.path + ": " + issue.message);
            }
            error = request.path + " does not read as a Visual Effect: " + reason;
            return false;
        }
    }
    vfx::compile(out.document, out.compiled, out.issues);
    out.seed = request.seed != 0 ? request.seed : out.document.seed;
    out.platform = request.platform;
    out.times = resolveVfxTimes(request, (double)out.document.duration);
    out.modulesKnown = request.modulesKnown;
    out.modulesAvailable = request.modulesAvailable;
    // a project's checks know its module selection (module_off reports before export, R38, AC52)
    if (!out.modulesKnown && project) {
        out.modulesKnown = true;
        out.modulesAvailable = vfxrProjectModules(project);
    }
    out.sceneDepth = request.sceneDepth;
    out.qa = project ? project->getVfxQaSettings() : request.qa;
    out.rounds = request.rounds.empty() && !out.path.empty() ? vfxFailRounds().previous(out.path) : request.rounds;
    if (project) {
        vfxrFindMissingAssets(project, out.document, out.missingAssets);
        if (!absolute.empty()) vfxrFindBake(project, absolute, out.bake);
        if (out.bake.exists && out.bake.readable) out.bake.currentRecipe = vfx::bakeRecipeHash(out.document);
    }
    return true;
}

// ---------------------------------------------------------------- estimates

vfxedit::VfxEstimates vfxedit::estimateVfx(const VfxRunInputs& inputs) {
    VfxEstimates est;
    const vfx::VfxDocument& doc = inputs.document;
    const vfx::CompiledEffect& compiled = inputs.compiled;
    est.timing = VfxTimingTable::compute(doc, inputs.resolve);
    const VfxrBenchRow& bench = vfxrBenchRow(inputs.platform);

    // ---- the layers, and their emitters
    std::vector<VfxrEmitterModel> models;
    std::vector<bool> hasEmitter;
    for (const VfxTimingRow& row : est.timing.rows) {
        VfxLayerEstimate e;
        e.id = row.id;
        e.name = row.name;
        e.type = row.type;
        e.enabled = row.enabled;
        e.index = compiled.findLayer(row.id);
        e.activeStart = row.activeStart;
        e.activeEnd = row.activeEnd;
        particles::ParticleEffectDocument played;
        bool read = false;
        const vfx::Layer* layer = doc.layers.find(row.id);
        if (row.particles && layer) {
            e.particles = true;
            particles::ParticleEffectDocument emitter;
            read = VfxTimingTable::emitterOf(*layer, inputs.resolve, emitter, e.emitterError);
            e.emitterRead = read;
            if (read) {
                played = VfxTimingTable::asPlayed(*layer, emitter);
                e.simulated = emitter.simulationMode == particles::SimulationMode::Simulated;
                e.looping = emitter.looping;
                e.maxParticles = emitter.maxParticles;
                e.emitters = std::max<uint32_t>(1u, (uint32_t)row.emitterRows.size());
                e.subEmitters = e.emitters > 1u;
                e.noise = emitter.noise.present && emitter.noise.enabled;
                e.ticksPerSecond = emitter.tickRate > 0 ? (double)emitter.tickRate : 60.0;
            }
        }
        if (e.index >= 0) {
            const vfx::CompiledLayer& c = compiled.layers[(size_t)e.index];
            e.screenSpace = c.screenSpace();
            e.drawCalls = vfxrDrawCalls(c, e.emitters);
            e.textures = vfxrTextures(doc, c, read ? &played : nullptr);
            if (c.type == vfx::LayerType::Ribbon && c.ribbon.stripIndex >= 0 && (size_t)c.ribbon.stripIndex < compiled.strips.size())
                e.ribbonVertices = compiled.strips[(size_t)c.ribbon.stripIndex].vertexCount();
        }
        models.push_back(read ? vfxrEmitterModel(played) : VfxrEmitterModel());
        hasEmitter.push_back(read);
        est.layers.push_back(std::move(e));
    }

    // ---- each Particles layer's count curve: its peak (bursts are where a count peaks)
    for (size_t l = 0; l < est.layers.size(); l++) {
        VfxLayerEstimate& e = est.layers[l];
        if (!hasEmitter[l] || !e.enabled) continue;
        const VfxrEmitterModel& m = models[l];
        const VfxTimingRow& row = est.timing.rows[l];
        const double localSpan = std::isinf(e.activeEnd) ? m.delay + std::max(m.duration, m.lifeHi) * 2.0 + m.lifeHi
                                                         : std::max(0.0, (double)e.activeEnd - (double)row.start);
        // the instants a count peaks at come first, so a tie keeps the exact time
        std::vector<double> candidates;
        for (const VfxrEmitterModel::Burst& burst : m.bursts) candidates.push_back(m.delay + burst.time);
        if (!m.forever) candidates.push_back(m.delay + m.duration);
        for (int k = 0; k <= kVfxrCountSamples; k++) candidates.push_back(localSpan * (double)k / (double)kVfxrCountSamples);
        for (double tau : candidates) {
            const double n = vfxrParticleCount(m, tau);
            if (n > e.uncappedPeak + 1e-9) {
                e.uncappedPeak = n;
                e.peakParticlesAt = (double)row.start + tau;
            }
        }
        e.peakParticles = e.maxParticles > 0 ? std::min(e.uncappedPeak, (double)e.maxParticles) : e.uncappedPeak;
    }

    // ---- the timeline's samples: evaluate, then frame and grid
    const double duration = std::max(1e-3, inputs.sampleEnd > 0.0 ? inputs.sampleEnd : (double)doc.duration);
    std::vector<double> sampleTimes;
    for (int k = 0; k < kVfxrTimelineSamples; k++)
        sampleTimes.push_back(vfxrRound3(doc.loop ? duration * k / kVfxrTimelineSamples : duration * k / (kVfxrTimelineSamples - 1)));

    vfx::FrameState frame;
    vfx::prepareFrameState(compiled, frame);
    vfx::EvalContext context;
    context.seed = inputs.seed;
    std::vector<std::vector<VfxrLayerAt>> at(sampleTimes.size(), std::vector<VfxrLayerAt>(est.layers.size()));
    std::vector<bool> screenPass(sampleTimes.size(), false), frameCopy(sampleTimes.size(), false);
    for (size_t s = 0; s < sampleTimes.size(); s++) {
        const double t = sampleTimes[s];
        context.time = (float)t;
        vfx::evaluate(compiled, context, frame);
        screenPass[s] = frame.totals.anyFlash || frame.totals.anyOverlay;
        frameCopy[s] = frame.totals.anyImpactFrame;
        for (size_t l = 0; l < est.layers.size(); l++) {
            const VfxLayerEstimate& e = est.layers[l];
            if (e.index < 0 || !e.enabled) continue;
            const vfx::CompiledLayer& c = compiled.layers[(size_t)e.index];
            const vfx::LayerFrame& f = frame.layers[(size_t)e.index];
            VfxrLayerAt& a = at[s][l];
            if (c.type == vfx::LayerType::Particles) {
                if (!hasEmitter[l] || t < e.activeStart || t > e.activeEnd) continue;
                const VfxrEmitterModel& m = models[l];
                a.particles = vfxrParticleCount(m, t - (double)est.timing.rows[l].start);
                if (e.maxParticles > 0) a.particles = std::min(a.particles, (double)e.maxParticles);
                a.live = a.particles > 0.0;
                const Vector3 centre = f.world * Vector3(0.0f, 0.0f, 0.0f);
                const float r = (float)m.reach;
                a.box.add(centre - Vector3(r, r, r));
                a.box.add(centre + Vector3(r, r, r));
                a.depth = 1.0;
                a.area = a.particles * m.size * m.size * 0.78539816339744830962;
                a.spread = true;
                continue;
            }
            if (!f.live) continue;
            a.live = true;
            a.box = f.bounds;
            switch (c.type) {
                case vfx::LayerType::Mesh:
                    vfxrMeshCover(c, a.depth, a.fill);
                    break;
                case vfx::LayerType::Ribbon:
                    if (!f.ribbon.drawable || f.ribbon.pathIndex < 0 || (size_t)f.ribbon.pathIndex >= compiled.paths.size()) {
                        a.depth = 0.0;
                        break;
                    }
                    a.depth = 1.0;
                    // the visible window of the path, Width x the Width Curve's typical 0.6, per strand
                    a.area = (double)compiled.paths[(size_t)f.ribbon.pathIndex].length * std::fabs((double)f.ribbon.hi - (double)f.ribbon.lo) *
                             (double)f.ribbon.width * 0.6 * (double)std::max<uint32_t>(1u, c.ribbon.params.strands);
                    break;
                case vfx::LayerType::Media:
                    a.depth = f.media.opacity > 0.0f ? 1.0 : 0.0;
                    break;
                case vfx::LayerType::Lettering:
                    a.depth = f.lettering.opacity > 0.0f ? 1.0 : 0.0;
                    a.fill = 0.5;
                    a.screenCentre = c.lettering.params.screenSpace;
                    break;
                default:
                    // Screen and Overlay draw in the shared screen pass; an Occluder writes no colour
                    a.depth = 0.0;
                    break;
            }
        }
    }

    // ---- the run's bounds and the layers'
    for (size_t l = 0; l < est.layers.size(); l++) {
        for (size_t s = 0; s < sampleTimes.size(); s++) {
            const VfxrLayerAt& a = at[s][l];
            if (!a.live || a.box.empty || a.screenCentre || est.layers[l].type == vfx::LayerType::Occluder) continue;
            est.layers[l].bounds.add(a.box);
            est.bounds.add(a.box);
        }
    }
    const VfxrView view = vfxrViewOf(doc, est.bounds);

    // ---- the grid at each sample
    std::vector<double> grid((size_t)kVfxrGrid * kVfxrGrid, 0.0);
    double ribbonPeakUs = 0.0, prepPeakUs = 0.0;
    for (size_t s = 0; s < sampleTimes.size(); s++) {
        std::fill(grid.begin(), grid.end(), 0.0);
        VfxSample sample;
        sample.t = sampleTimes[s];
        double strongest = 0.0;
        std::string strongestLayer;
        double ribbonUs = 0.0;
        for (size_t l = 0; l < est.layers.size(); l++) {
            const VfxrLayerAt& a = at[s][l];
            VfxLayerEstimate& e = est.layers[l];
            if (!a.live) continue;
            sample.liveLayers++;
            sample.particles += a.particles;
            sample.drawCalls += e.drawCalls;
            if (e.type == vfx::LayerType::Ribbon) ribbonUs += (double)e.ribbonVertices * bench.ribbonVertexUs;
            if (a.depth <= 0.0) continue;
            double layers = a.depth;
            if (a.screenCentre) {
                vfxrSplat(grid, kVfxrGrid * 0.3, kVfxrGrid * 0.4, kVfxrGrid * 0.7, kVfxrGrid * 0.6, layers * a.fill);
            } else if (!a.box.empty) {
                const VfxrRect r = vfxrProject(view, a.box);
                const double scale = (double)kVfxrGrid / view.side;
                double gx0 = (r.x0 - view.x0) * scale, gx1 = (r.x1 - view.x0) * scale;
                double gy0 = (r.y0 - view.y0) * scale, gy1 = (r.y1 - view.y0) * scale;
                const double rectArea = std::max(1e-6, (r.x1 - r.x0) * (r.y1 - r.y0));
                double fill = a.fill;
                if (a.spread) {
                    layers = a.area / rectArea;
                    fill = 1.0;
                } else if (a.area > 0.0) {
                    fill = std::clamp(a.area / rectArea, 0.02, 1.0);
                }
                // the covered share as a smaller box about the same centre: its area, at full depth
                const double shrink = std::sqrt(std::clamp(fill, 0.0, 1.0));
                const double cx = 0.5 * (gx0 + gx1), cy = 0.5 * (gy0 + gy1);
                gx0 = cx + (gx0 - cx) * shrink;
                gx1 = cx + (gx1 - cx) * shrink;
                gy0 = cy + (gy0 - cy) * shrink;
                gy1 = cy + (gy1 - cy) * shrink;
                vfxrSplat(grid, gx0, gy0, std::max(gx1, gx0 + 1e-3), std::max(gy1, gy0 + 1e-3), layers);
            }
            if (layers > e.peakLayers) {
                e.peakLayers = layers;
                e.avgLayers = layers;
                e.peakAt = sample.t;
            }
            if (layers > strongest) {
                strongest = layers;
                strongestLayer = e.id;
            }
        }
        if (screenPass[s]) {
            // every live flash and overlay of the instance: one full-screen draw (R53), and a frame copy for an Impact Frame
            for (double& cell : grid) cell += 1.0;
            sample.drawCalls += 1u + (frameCopy[s] ? 1u : 0u);
        }
        double sum = 0.0;
        int covered = 0, visible = 0;
        for (double cell : grid) {
            sample.peakLayers = std::max(sample.peakLayers, cell);
            if (cell > 0.01) {
                sum += cell;
                covered++;
            }
            if (cell >= 0.05) visible++;
        }
        sample.avgLayers = covered ? sum / covered : 0.0;
        sample.coverage = 100.0 * visible / (double)grid.size();
        if (sample.peakLayers > est.peakLayers) {
            est.peakLayers = sample.peakLayers;
            est.overdrawAt = sample.t;
            est.overdrawLayer = strongestLayer;
        }
        est.avgLayers = std::max(est.avgLayers, sample.avgLayers);
        if (sample.drawCalls > est.drawCallsPeak) {
            est.drawCallsPeak = sample.drawCalls;
            est.drawCallsAt = sample.t;
        }
        if (sample.particles > est.particlesPeak) {
            est.particlesPeak = sample.particles;
            est.particlesAt = sample.t;
        }
        est.livePeak = std::max(est.livePeak, sample.liveLayers);
        ribbonPeakUs = std::max(ribbonPeakUs, ribbonUs);
        prepPeakUs = std::max(prepPeakUs, (double)sample.drawCalls * bench.drawPrepUs);
        est.samples.push_back(sample);
    }

    // ---- cost: every layer is evaluated every frame; draws and ribbons at their busiest sample;
    // each Particles layer at its own peak, from the particle checks' bench table
    uint32_t compiledLayers = 0;
    for (const VfxLayerEstimate& e : est.layers) compiledLayers += e.index >= 0 && e.enabled ? 1u : 0u;
    est.evalMs = (double)compiledLayers * bench.layerEvalUs / 1000.0;
    est.ribbonMs = ribbonPeakUs / 1000.0;
    est.prepMs = prepPeakUs / 1000.0;
    for (size_t l = 0; l < est.layers.size(); l++) {
        VfxLayerEstimate& e = est.layers[l];
        if (e.index < 0 || !e.enabled) continue;
        double us = bench.layerEvalUs + (double)e.ribbonVertices * bench.ribbonVertexUs;
        if (e.particles && hasEmitter[l]) {
            ParticleMeasurements m;
            m.peak = (uint32_t)std::llround(e.peakParticles);
            m.emitters = e.emitters;
            m.noise = e.noise;
            m.ticksPerSecond = e.ticksPerSecond;
            const VfxrJson cost = ParticleEffectChecks::cost(m, inputs.platform);
            const double particleMs = cost.value("sim_ms", 0.0) + cost.value("prep_ms", 0.0);
            est.particlesMs += particleMs;
            us += particleMs * 1000.0;
        } else {
            us += (double)e.drawCalls * bench.drawPrepUs;
        }
        e.cpuMs = us / 1000.0;
    }
    est.cpuMs = est.evalMs + est.ribbonMs + est.prepMs + est.particlesMs;

    // ---- state_hash: the frames at the sampled times (the timeline's with frames 0), the seed, and
    // the emitters' own state when the caller simulated them
    uint64_t h = 1469598103934665603ull;
    h = vfxrFnv(&inputs.seed, sizeof(inputs.seed), h);
    const std::vector<double>& hashTimes = inputs.times.empty() ? sampleTimes : inputs.times;
    for (double t : hashTimes) {
        context.time = (float)t;
        vfx::evaluate(compiled, context, frame);
        const uint64_t frameHash = vfx::frameStateHash(frame);
        h = vfxrFnv(&frameHash, sizeof(frameHash), h);
    }
    for (const auto& [layer, emitterHash] : inputs.emitterHashes) {
        h = vfxrFnv(layer.data(), layer.size(), h);
        h = vfxrFnv(&emitterHash, sizeof(emitterHash), h);
    }
    est.stateHash = vfxrHashText(h);
    return est;
}

// ---------------------------------------------------------------- the report

qa::Json vfxedit::buildVfxReport(const VfxRunInputs& inputs) {
    const VfxEstimates est = estimateVfx(inputs);
    const VfxrBenchRow& bench = vfxrBenchRow(inputs.platform);
    const char* note = "estimate, not measured on a device";

    VfxrJson layers = VfxrJson::array();
    for (const VfxLayerEstimate& e : est.layers) {
        VfxrJson row = {{"id", e.id}, {"name", e.name}, {"type", vfx::layerTypeKey(e.type)}, {"enabled", e.enabled},
                    {"active", {vfxrTimeJson(e.activeStart), vfxrTimeJson(e.activeEnd)}}};
        row["peak_particles"] = e.particles && e.emitterRead ? VfxrJson((uint64_t)std::llround(e.peakParticles)) : VfxrJson(nullptr);
        row["peak_at"] = e.particles && e.emitterRead ? VfxrJson(vfxrRound3(e.peakParticlesAt)) : VfxrJson(nullptr);
        row["draw_calls_est"] = e.drawCalls;
        row["overdraw"] = {{"avg_layers", vfxrRound2(e.avgLayers)}, {"peak_layers", vfxrRound2(e.peakLayers)}, {"peak_at", vfxrRound3(e.peakAt)}};
        row["bounds"] = vfxrBoundsJson(e.bounds);
        row["textures"] = e.textures;
        row["cost"] = {{"method", "estimate_from_bench_table"}, {"note", note}, {"cpu_ms", vfxrRound3(e.cpuMs)}};
        layers.push_back(row);
    }

    // what the renderer measured, when it did
    VfxrJson frames = VfxrJson::array();
    double maxCoverage = 0.0, maxClipped = 0.0, maxLuma = 0.0;
    for (const VfxFrameStats& f : inputs.stats) {
        const double pixels = std::max(1.0, (double)f.width * (double)f.height);
        const double coverage = 100.0 * (double)f.composite.coveragePixels / pixels;
        const double clipped = f.composite.coveragePixels ? 100.0 * (double)f.composite.clippedPixels / (double)f.composite.coveragePixels : 0.0;
        maxCoverage = std::max(maxCoverage, coverage);
        maxClipped = std::max(maxClipped, clipped);
        maxLuma = std::max(maxLuma, (double)f.composite.maxLuma);
        VfxrJson item = {{"t", vfxrRound3(f.time)}, {"coverage", vfxrRound3(coverage)}, {"max_luma", vfxrRound3(f.composite.maxLuma)},
                     {"clipped_percent", vfxrRound2(clipped)}};
        // where the effect drew in the frame, in its pixels (min inclusive, max exclusive)
        if (!f.composite.bounds.empty)
            item["drawn_box"] = {(int)f.composite.bounds.minX, (int)f.composite.bounds.minY, (int)f.composite.bounds.maxX, (int)f.composite.bounds.maxY};
        if (!f.layers.empty()) {
            VfxrJson perLayer = VfxrJson::object();
            for (const VfxLayerStats& l : f.layers) {
                perLayer[l.layer] = {{"live", l.live}, {"coverage", vfxrRound3(100.0 * (double)l.coveragePixels / pixels)}, {"max_luma", vfxrRound3(l.maxLuma)}};
                if (l.particles >= 0) perLayer[l.layer]["particles"] = l.particles;
            }
            item["layers"] = perLayer;
        }
        frames.push_back(item);
    }

    VfxrJson totals = {{"layers", est.layers.size()}, {"live_peak", est.livePeak}, {"draw_calls_peak", est.drawCallsPeak},
                   {"draw_calls_at", vfxrRound3(est.drawCallsAt)}, {"particles_peak", (uint64_t)std::llround(est.particlesPeak)},
                   {"particles_at", vfxrRound3(est.particlesAt)}};
    totals["overdraw"] = {{"method", "analytic: each live layer's evaluated bounds on a 64 x 64 grid over the run's framing, at the timeline's samples"},
                          {"avg_layers", vfxrRound2(est.avgLayers)}, {"peak_layers", vfxrRound2(est.peakLayers)}, {"peak_at", vfxrRound3(est.overdrawAt)},
                          {"layer", est.overdrawLayer}};
    totals["bounds"] = vfxrBoundsJson(est.bounds);
    totals["cost"] = {{"method", "estimate_from_bench_table"}, {"note", note}, {"platform", bench.platform}, {"basis", bench.basis},
                      {"cpu_ms", vfxrRound3(est.cpuMs)}, {"eval_ms", vfxrRound3(est.evalMs)}, {"ribbon_ms", vfxrRound3(est.ribbonMs)},
                      {"prep_ms", vfxrRound3(est.prepMs)}, {"particles_ms", vfxrRound3(est.particlesMs)}};
    if (!inputs.stats.empty())
        totals["pixels"] = {{"max_coverage", vfxrRound3(maxCoverage)}, {"clipped_percent", vfxrRound2(maxClipped)}, {"max_luma", vfxrRound3(maxLuma)}};

    VfxrJson timeline = VfxrJson::array();
    for (const VfxSample& s : est.samples)
        timeline.push_back({vfxrRound3(s.t), s.liveLayers, (uint64_t)std::llround(s.particles), vfxrRound3(s.coverage)});

    VfxrJson fixes = VfxrJson::array();
    VfxrJson rows = VfxChecks::rows(inputs, est, fixes);
    const bool stop = qa::countRounds(rows, inputs.rounds, inputs.qa.fixRounds);
    const std::string verdict = qa::verdict(rows);
    const std::string guidance = qa::guidance(stop, verdict == "FAIL", inputs.qa.fixRounds, "then preview_vfx (or check --vfx) again", VfxChecks::CLOSING);

    std::string next;
    if (stop) next = guidance;
    else if (!fixes.empty()) next = "Apply fixes[0].op with edit_vfx {path, ops: [op]}, then check again.";
    else if (inputs.stats.empty()) next = "preview_vfx with frames above 0 renders a filmstrip and judges the pixel checks; look at it.";
    else next = guidance;

    VfxrJson times = VfxrJson::array();
    for (double t : inputs.times) times.push_back(vfxrRound3(t));
    VfxrJson report = {{"format", "jasperengine.vfx-check"}, {"version", 1}, {"verdict", verdict}, {"seed", inputs.seed},
                   {"state_hash", est.stateHash}, {"platform", inputs.platform}, {"path", inputs.path},
                   {"duration", vfxrRound3(inputs.document.duration)}, {"loop", inputs.document.loop},
                   {"frames", inputs.stats.size()}, {"times", times}};
    report["layers"] = layers;
    report["totals"] = totals;
    report["timeline"] = timeline;
    if (!frames.empty()) report["frame_stats"] = frames;
    report["checks"] = rows;
    report["fixes"] = fixes;
    report["thresholds"] = VfxChecks::thresholds(inputs.qa);
    report["guidance"] = guidance;
    report["next"] = next;
    return report;
}

bool vfxedit::runVfxCheck(Project* project, const VfxPreviewRequest& request, qa::Json& report, std::string& error, VfxPreviewSource* source) {
    VfxRunInputs inputs;
    if (!buildVfxRunInputs(project, request, inputs, error)) return false;
    VfxPreviewSource* renderer = source ? source : vfxPreviewSource();
    if (!inputs.times.empty() && renderer) {
        if (!renderer->measure(request, inputs, error)) return false;
        if (inputs.stats.size() != inputs.times.size()) {
            error = "The renderer measured " + std::to_string(inputs.stats.size()) + " frames for " + std::to_string(inputs.times.size()) + " times.";
            return false;
        }
    }
    report = buildVfxReport(inputs);
    return true;
}

std::string vfxedit::vfxReportText(const std::string& scope, const qa::Json& report) {
    const VfxrJson& totals = report["totals"];
    char head[256];
    std::snprintf(head, sizeof(head), ": %zu layers, %u draws and %llu particles at the busiest, %.3g overdraw layers at the peak. Verdict %s.",
                  report["layers"].size(), totals.value("draw_calls_peak", 0u), (unsigned long long)totals.value("particles_peak", (uint64_t)0),
                  totals["overdraw"].value("peak_layers", 0.0), report.value("verdict", "").c_str());
    std::string text = scope + head;
    text += " Seed " + std::to_string(report.value("seed", 0u)) + ", state_hash " + report.value("state_hash", "") + ".";
    for (const VfxrJson& check : report["checks"]) text += "\n" + qa::rowLine(check);
    const VfxrJson& cost = totals["cost"];
    text += "\nCost on " + cost.value("platform", "") + ": " + VfxrJson(cost["cpu_ms"]).dump() + " ms a frame (estimate, not measured on a device).";
    if (!report["thresholds"]["changed"].empty()) text += "\nThresholds changed from their defaults: " + report["thresholds"]["changed"].dump() + ".";
    text += "\n" + report.value("guidance", "");
    return text;
}
