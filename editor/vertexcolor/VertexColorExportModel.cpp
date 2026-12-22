// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Export as Model (docs/specs/V1-vertex-colors.md R61): one self-contained binary glTF with COLOR_0
// on every painted primitive (in the component's format) and hard color edges split into their own
// vertices, every other attribute and morph target following the split.
// - A Model's file is written again: the JSON is kept as it was read; every bufferView is moved into
//   the one GLB buffer (compressed ones decoded), a mesh several nodes use is copied for the painted
//   node, images keep their files (their URIs made relative to the new file). With Merge Static
//   Meshes, each merged submesh is the file primitive it was made of (the loader's order, checked
//   against the paint's topology).
// - A plain mesh (a built-in primitive) and an OBJ Model are written from their CPU geometry: one
//   node, a primitive per submesh, a metallic-roughness material per submesh from its material.
// Replace in Scene puts the new file in the Model's place (a plain mesh becomes a Model of it) and
// removes the component, in one undo step (the LatticeBakeCmd pattern).

#include "VertexColorEditing.h"
#include "VertexColorEditorInternal.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/CommandNames.h"
#include "command/type/AddComponentCmd.h"
#include "command/type/LatticeBakeCmd.h"
#include "command/type/ModelLoadCmd.h"
#include "command/type/RemoveComponentCmd.h"
#include "component/ModelComponent.h"
#include "component/VertexColorsComponent.h"
#include "io/AtomicFile.h"
#include "io/watch/FileWatchService.h"
#include "model/GltfDocument.h"
#include "model/ModelCookQueue.h"
#include "subsystem/VertexColorScene.h"
#include "texture/Material.h"
#include "util/FbxImporter.h"
#include "util/FileUtils.h"
#include "vertexcolor/VertexColorSplit.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <string_view>

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::vertexcolor {

namespace vcd = jasperengine::editor::vertexcolor::detail;
using GltfJson = GltfDocument::Json;

namespace {

    void vcAlign4(std::vector<uint8_t>& bin) {
        while (bin.size() % 4 != 0) bin.push_back(0);
    }

    // a new bufferView of `bytes` in the bin; its index
    size_t vcAddView(GltfJson& root, std::vector<uint8_t>& bin, const std::vector<uint8_t>& bytes, int target) {
        vcAlign4(bin);
        GltfJson view = {{"buffer", 0}, {"byteOffset", bin.size()}, {"byteLength", bytes.size()}};
        if (target) view["target"] = target;
        bin.insert(bin.end(), bytes.begin(), bytes.end());
        root["bufferViews"].push_back(view);
        return root["bufferViews"].size() - 1;
    }

    size_t vcAddAccessor(GltfJson& root, GltfJson accessor) {
        root["accessors"].push_back(std::move(accessor));
        return root["accessors"].size() - 1;
    }

    // the accessor's elements picked by `source` (one output element per entry), dense, as a new accessor
    bool vcRemapAccessor(const GltfDocument& doc, GltfJson& root, std::vector<uint8_t>& bin, size_t accessor, const std::vector<uint32_t>& source,
                         size_t& out, std::string& error) {
        std::vector<uint8_t> raw;
        GltfAccessorLayout layout;
        if (!doc.readAccessorRaw(accessor, raw, layout, error)) return false;
        std::vector<uint8_t> bytes(source.size() * layout.elementSize);
        for (size_t i = 0; i < source.size(); i++) {
            if (source[i] >= layout.count) {
                error = "accessor " + std::to_string(accessor) + " has fewer elements than the paint's vertices";
                return false;
            }
            std::memcpy(bytes.data() + i * layout.elementSize, raw.data() + (size_t)source[i] * layout.elementSize, layout.elementSize);
        }
        const GltfJson& old = doc.json()["accessors"][accessor];
        GltfJson created = {{"bufferView", vcAddView(root, bin, bytes, gltf::ARRAY_BUFFER)}, {"componentType", layout.componentType},
                        {"count", source.size()}, {"type", old.value("type", std::string("SCALAR"))}};
        if (layout.normalized) created["normalized"] = true;
        // the same values: the bounds stay true
        if (old.contains("min")) created["min"] = old["min"];
        if (old.contains("max")) created["max"] = old["max"];
        out = vcAddAccessor(root, std::move(created));
        return true;
    }

    size_t vcColorAccessor(GltfJson& root, std::vector<uint8_t>& bin, const std::vector<Vector4>& values, vc::Format format) {
        std::vector<uint8_t> bytes;
        GltfJson accessor = {{"count", values.size()}, {"type", "VEC4"}};
        if (format == vc::Format::RGBA8) {
            // glTF's normalized bytes, linear as COLOR_0 is
            bytes.resize(values.size() * 4);
            for (size_t i = 0; i < values.size(); i++) {
                const float c[4] = {values[i].x, values[i].y, values[i].z, values[i].w};
                for (int k = 0; k < 4; k++) bytes[i * 4 + (size_t)k] = (uint8_t)(std::min(1.0f, std::max(0.0f, c[k])) * 255.0f + 0.5f);
            }
            accessor["componentType"] = gltf::UNSIGNED_BYTE;
            accessor["normalized"] = true;
        } else {
            // glTF has no half floats: High Precision exports as floats
            bytes.resize(values.size() * 16);
            for (size_t i = 0; i < values.size(); i++) {
                const float c[4] = {values[i].x, values[i].y, values[i].z, values[i].w};
                std::memcpy(bytes.data() + i * 16, c, 16);
            }
            accessor["componentType"] = gltf::FLOAT;
        }
        accessor["bufferView"] = vcAddView(root, bin, bytes, gltf::ARRAY_BUFFER);
        return vcAddAccessor(root, std::move(accessor));
    }

    size_t vcIndexAccessor(GltfJson& root, std::vector<uint8_t>& bin, const std::vector<uint32_t>& indices, size_t vertexCount) {
        std::vector<uint8_t> bytes;
        int type = gltf::UNSIGNED_INT;
        if (vertexCount <= 65535) {
            type = gltf::UNSIGNED_SHORT;
            bytes.resize(indices.size() * 2);
            for (size_t i = 0; i < indices.size(); i++) {
                const uint16_t value = (uint16_t)indices[i];
                std::memcpy(bytes.data() + i * 2, &value, 2);
            }
        } else {
            bytes.resize(indices.size() * 4);
            std::memcpy(bytes.data(), indices.data(), bytes.size());
        }
        return vcAddAccessor(root, {{"bufferView", vcAddView(root, bin, bytes, gltf::ELEMENT_ARRAY_BUFFER)}, {"componentType", type},
                                    {"count", indices.size()}, {"type", "SCALAR"}});
    }

    bool vcRemoveExtension(GltfJson& root, const char* list, const char* name) {
        if (!root.contains(list) || !root[list].is_array()) return false;
        GltfJson kept = GltfJson::array();
        for (const GltfJson& item : root[list]) {
            if (!(item.is_string() && item.get<std::string>() == name)) kept.push_back(item);
        }
        const bool removed = kept.size() != root[list].size();
        if (kept.empty()) root.erase(list);
        else root[list] = std::move(kept);
        return removed;
    }

    std::string vcSafeName(const std::string& entityName) {
        std::string name;
        for (const char c : entityName) name += (c == '/' || c == '\\' || c == ':') ? '_' : c;
        return name;
    }

    std::string vcDefaultPath(const std::string& modelPath, const std::string& entityName) {
        const fs::path model = FileUtils::pathFromUtf8(modelPath);
        return (model.parent_path() / FileUtils::pathFromUtf8(FileUtils::pathToUtf8(model.stem()) + " (" + vcSafeName(entityName) + ").glb")).generic_string();
    }

    // the floats of `count` elements of `components` each, as a new accessor (POSITION gets its bounds)
    size_t vcFloatAccessor(GltfJson& root, std::vector<uint8_t>& bin, const float* values, size_t count, int components, bool bounds) {
        std::vector<uint8_t> bytes(count * (size_t)components * 4);
        if (!bytes.empty()) std::memcpy(bytes.data(), values, bytes.size());
        GltfJson accessor = {{"bufferView", vcAddView(root, bin, bytes, gltf::ARRAY_BUFFER)}, {"componentType", gltf::FLOAT},
                         {"count", count}, {"type", gltf::typeName(components)}};
        if (bounds && count > 0) {
            GltfJson lo = GltfJson::array(), hi = GltfJson::array();
            for (int k = 0; k < components; k++) {
                float a = values[k], b = values[k];
                for (size_t i = 1; i < count; i++) {
                    a = std::min(a, values[i * (size_t)components + (size_t)k]);
                    b = std::max(b, values[i * (size_t)components + (size_t)k]);
                }
                lo.push_back(a);
                hi.push_back(b);
            }
            accessor["min"] = lo;
            accessor["max"] = hi;
        }
        return vcAddAccessor(root, std::move(accessor));
    }

    constexpr uint32_t kVcNone = 0xffffffffu;

    // The painted mesh is the file's primitive as its import made it: Optimize Mesh reorders its
    // triangles and vertices and Weld Vertices merges equal vertices, so its order can be another
    // than the file's (a painted model is cooked again in the file's order, but a bake can come
    // before that cook loads). Empty: the file's own order.
    struct VcFileMap {
        std::vector<uint32_t> painted;   // per file vertex: its painted vertex
        std::vector<uint32_t> file;      // per painted vertex: one of its file vertices
        bool identity() const { return painted.empty(); }
    };

    // one attribute of the file primitive as floats, empty when absent or of another count
    std::vector<float> vcFileStream(const GltfDocument& doc, const GltfJson& primitive, const char* name, size_t count, int components) {
        size_t accessor = 0;
        std::vector<float> values;
        int got = 0;
        std::string ignored;
        if (!GltfDocument::getIndex(primitive["attributes"], name, accessor) || !doc.readAccessorFloats(accessor, values, got, ignored) ||
            got < components || values.size() != count * (size_t)got)
            return {};
        if (got == components) return values;
        std::vector<float> out(count * (size_t)components);
        for (size_t v = 0; v < count; v++)
            for (int k = 0; k < components; k++) out[v * (size_t)components + (size_t)k] = values[v * (size_t)got + (size_t)k];
        return out;
    }

    // Maps the file primitive's vertices to the painted ones (R9 topology): the same triangles in
    // the same order is the identity; else each file triangle is found among the painted triangles
    // (in any order and rotation) by its corners' positions, normals, UVs and colors, within what
    // Mesh Compression moves them. Every painted triangle is used once and every file vertex becomes
    // one painted vertex, or the file is not what was painted.
    bool vcMapFile(const GltfDocument& doc, const GltfJson& primitive, const vc::MeshView& view, const vc::TargetData& target,
                   const std::function<float()>& scaleOf, VcFileMap& map, std::string& why) {
        size_t position = 0;
        GltfAccessorLayout layout;
        if (!GltfDocument::getIndex(primitive["attributes"], "POSITION", position) || !doc.accessorLayout(position, layout, why)) {
            if (why.empty()) why = "it has no POSITION";
            return false;
        }
        vc::MeshView probe;
        probe.positions.resize(layout.count);
        size_t indices = 0;
        if (GltfDocument::getIndex(primitive, "indices", indices)) {
            if (!doc.readIndices(indices, probe.indices, why)) return false;
        } else {
            probe.indices.resize(layout.count);
            for (uint32_t i = 0; i < (uint32_t)layout.count; i++) probe.indices[i] = i;
        }
        if (probe.fingerprint().sameTopology(target.fingerprint) && layout.count == target.base.size()) return true;

        const size_t count = layout.count;
        const float scale = scaleOf();
        const std::vector<uint32_t>& fileIndices = probe.indices;
        if (fileIndices.size() != view.indices.size()) {
            why = "the file has " + std::to_string(fileIndices.size() / 3) + " triangles, the painted mesh " + std::to_string(view.triangleCount());
            return false;
        }
        for (uint32_t index : fileIndices) {
            if (index >= count) {
                why = "the file's indices reach past its vertices";
                return false;
            }
        }
        const std::vector<float> positions = vcFileStream(doc, primitive, "POSITION", count, 3);
        if (positions.empty()) {
            why = "its POSITION cannot be read";
            return false;
        }
        const uint32_t painted = view.vertexCount();
        const std::vector<float> normals = view.normals.size() == painted ? vcFileStream(doc, primitive, "NORMAL", count, 3) : std::vector<float>();
        const std::vector<float> uv0 = view.uv0.size() == painted ? vcFileStream(doc, primitive, "TEXCOORD_0", count, 2) : std::vector<float>();
        const std::vector<float> uv1 = view.uv1.size() == painted ? vcFileStream(doc, primitive, "TEXCOORD_1", count, 2) : std::vector<float>();
        std::vector<float> colors = view.assetColors.size() == painted ? vcFileStream(doc, primitive, "COLOR_0", count, 4) : std::vector<float>();
        if (colors.empty() && view.assetColors.size() == painted) {
            // a COLOR_0 of three components reads as opaque
            const std::vector<float> rgb = vcFileStream(doc, primitive, "COLOR_0", count, 3);
            for (size_t v = 0; v < rgb.size() / 3; v++) colors.insert(colors.end(), {rgb[v * 3], rgb[v * 3 + 1], rgb[v * 3 + 2], 1.0f});
        }

        // what the lossiest Mesh Compression moves a value by, at most (positions: a share of the
        // mesh's size, as its exponent is shared)
        const Vector3 lo = view.bounds.isNull() ? Vector3() : view.bounds.getMinimum();
        const Vector3 hi = view.bounds.isNull() ? Vector3() : view.bounds.getMaximum();
        float extent = 0.0f;
        for (size_t a = 0; a < 3; a++) extent = std::max(extent, std::max(std::fabs(lo[a]), std::fabs(hi[a])));
        const float reach = std::max(1e-7f, 1e-3f * std::max(extent, (hi - lo).length()));
        const float normalReach = 0.05f, uvReach = 0.01f, colorReach = 0.01f;
        // the painted vertices a file vertex can be, with how far they are (each term under 1)
        std::vector<std::vector<std::pair<uint32_t, float>>> candidates(count);
        std::vector<uint32_t> nearby;
        for (size_t v = 0; v < count; v++) {
            const Vector3 p(positions[v * 3] * scale, positions[v * 3 + 1] * scale, positions[v * 3 + 2] * scale);
            nearby.clear();
            view.queryLogical(p, reach, nearby);
            for (uint32_t logical : nearby) {
                for (uint32_t m = view.memberStart[logical]; m < view.memberStart[logical + 1]; m++) {
                    const uint32_t w = view.members[m];
                    float score = (p - view.positions[w]).squaredLength() / (reach * reach);
                    bool close = score <= 1.0f;
                    auto term = [&](float distance, float limit) {
                        close = close && distance <= limit;
                        score += (distance * distance) / (limit * limit);
                    };
                    if (!normals.empty())
                        term((Vector3(normals[v * 3], normals[v * 3 + 1], normals[v * 3 + 2]) - view.normals[w]).length(), normalReach);
                    if (!uv0.empty()) term((Vector2(uv0[v * 2], uv0[v * 2 + 1]) - view.uv0[w]).length(), uvReach);
                    if (!uv1.empty()) term((Vector2(uv1[v * 2], uv1[v * 2 + 1]) - view.uv1[w]).length(), uvReach);
                    if (!colors.empty()) {
                        const Vector4& c = view.assetColors[w];
                        term(std::max(std::max(std::fabs(colors[v * 4] - c.x), std::fabs(colors[v * 4 + 1] - c.y)),
                                      std::max(std::fabs(colors[v * 4 + 2] - c.z), std::fabs(colors[v * 4 + 3] - c.w))), colorReach);
                    }
                    if (close) candidates[v].push_back({w, score});
                }
            }
        }
        auto scoreOf = [&](uint32_t v, uint32_t w) {
            for (const auto& [candidate, score] : candidates[v])
                if (candidate == w) return score;
            return -1.0f;
        };

        // Each file triangle takes the closest unused painted triangle. Twins (duplicate triangles, or
        // vertices whose compared attributes are equal) score the same: the choice is free when their
        // painted values are the same, and the bake stops when they are not (it would be a guess).
        map.painted.assign(count, kVcNone);
        std::vector<bool> used(view.triangleCount(), false);
        size_t unmatched = 0, ambiguous = 0, splits = 0;
        for (size_t t = 0; t < fileIndices.size() / 3; t++) {
            const uint32_t corners[3] = {fileIndices[t * 3], fileIndices[t * 3 + 1], fileIndices[t * 3 + 2]};
            uint32_t best = kVcNone, bestVertices[3] = {kVcNone, kVcNone, kVcNone};
            Vector4 bestValues[3];
            float bestScore = 0.0f;
            bool tied = false;
            for (const auto& [first, firstScore] : candidates[corners[0]]) {
                for (uint32_t c = view.vertexCornerStart[first]; c < view.vertexCornerStart[first + 1]; c++) {
                    const uint32_t corner = view.vertexCorners[c];
                    const uint32_t triangle = corner / 3, k = corner % 3;
                    // (a triangle reached again through another of its corners is the same one)
                    if (used[triangle] || triangle == best) continue;
                    const uint32_t at[3] = {corner, triangle * 3 + (k + 1) % 3, triangle * 3 + (k + 2) % 3};
                    const uint32_t vertices[3] = {first, view.indices[at[1]], view.indices[at[2]]};
                    const float second = scoreOf(corners[1], vertices[1]), third = scoreOf(corners[2], vertices[2]);
                    if (second < 0.0f || third < 0.0f) continue;
                    // a twin that keeps a file vertex on the painted vertex its other triangles chose wins
                    float score = firstScore + second + third;
                    for (int i = 0; i < 3; i++)
                        if (map.painted[corners[i]] != kVcNone && map.painted[corners[i]] != vertices[i]) score += 1000.0f;
                    Vector4 values[3];
                    for (int i = 0; i < 3; i++) values[i] = target.cornerValue(at[i], view.indices);
                    if (best != kVcNone && std::fabs(score - bestScore) <= 1e-4f) {
                        for (int i = 0; i < 3; i++) tied = tied || values[i] != bestValues[i];
                        continue;
                    }
                    if (best == kVcNone || score < bestScore) {
                        best = triangle;
                        bestScore = score;
                        tied = false;
                        for (int i = 0; i < 3; i++) {
                            bestVertices[i] = vertices[i];
                            bestValues[i] = values[i];
                        }
                    }
                }
            }
            if (best == kVcNone) {
                unmatched++;
                continue;
            }
            if (tied) ambiguous++;
            used[best] = true;
            for (int i = 0; i < 3; i++) {
                uint32_t& mapped = map.painted[corners[i]];
                if (mapped == kVcNone) mapped = bestVertices[i];
                else if (mapped != bestVertices[i]) splits++;
            }
        }
        const std::string triangles = std::to_string(fileIndices.size() / 3);
        if (unmatched > 0) {
            why = std::to_string(unmatched) + " of the file's " + triangles + " triangles match no painted triangle";
            return false;
        }
        if (ambiguous > 0) {
            why = std::to_string(ambiguous) + " of the file's " + triangles + " triangles match several painted triangles of different colors";
            return false;
        }
        if (splits > 0) {
            why = std::to_string(splits) + " corners of the file put a vertex on two painted vertices";
            return false;
        }
        // a vertex no triangle draws (Optimize Mesh drops it): the painted vertex its attributes
        // equal, when every such vertex holds the same value
        size_t undrawn = 0;
        for (size_t v = 0; v < count; v++) {
            if (map.painted[v] != kVcNone) continue;
            bool single = !candidates[v].empty();
            for (const auto& candidate : candidates[v]) single = single && target.base[candidate.first] == target.base[candidates[v][0].first];
            if (single) map.painted[v] = candidates[v][0].first;
            else undrawn++;
        }
        if (undrawn > 0) {
            why = std::to_string(undrawn) + " of the file's vertices that no triangle draws match no single painted vertex";
            return false;
        }
        map.file.assign(painted, kVcNone);
        for (size_t v = 0; v < count; v++)
            if (map.file[map.painted[v]] == kVcNone) map.file[map.painted[v]] = (uint32_t)v;
        // every painted triangle has a file triangle, so a painted vertex without a file vertex is drawn
        // by none: what it copies is never seen
        for (uint32_t& v : map.file)
            if (v == kVcNone) v = 0;
        return true;
    }

    // R2: with Merge Static Meshes the targets are the merged submeshes. The loader fills them node by
    // node (the nodes with a mesh, ascending) and primitive by primitive, then reverses the list.
    std::vector<vc::TargetKey> vcMergedFileKeys(const GltfJson& root) {
        std::vector<vc::TargetKey> flat;
        if (!root.contains("nodes") || !root.contains("meshes")) return flat;
        for (size_t n = 0; n < root["nodes"].size(); n++) {
            size_t mesh = 0;
            if (!GltfDocument::getIndex(root["nodes"][n], "mesh", mesh) || mesh >= root["meshes"].size()) continue;
            const GltfJson& primitives = root["meshes"][mesh]["primitives"];
            for (size_t p = 0; primitives.is_array() && p < primitives.size(); p++) {
                vc::TargetKey key;
                key.node = (int32_t)n;
                key.primitive = (int32_t)p;
                flat.push_back(key);
            }
        }
        std::reverse(flat.begin(), flat.end());
        return flat;
    }

    // ---- a Model's file written again

    bool vcRewriteModelFile(Project* project, Scene* scene, Entity entity, const ModelComponent& model, const vc::Data& data,
                            const ExportModelOptions& options, const fs::path& destination, std::vector<uint8_t>& glb, std::string& error) {
        const std::string name = scene->getEntityName(entity);
        fs::path source = vcd::absoluteAssetPath(*project, model.filename.path);
        if (FbxImporter::isFbxFile(source)) source = project->getImportedModelPath(source);
        GltfDocument doc;
        std::string why;
        if (!doc.load(source, why)) {
            error = "The model's file could not be read: " + why;
            return false;
        }
        for (const std::string& required : doc.requiredExtensions()) {
            if (required == "KHR_draco_mesh_compression") {
                error = "The model is Draco-compressed: export it without Draco from its tool, then paint and export again.";
                return false;
            }
        }

        GltfJson root = doc.json();
        std::vector<uint8_t> bin;
        // every existing bufferView into the one buffer, decoded
        if (root.contains("bufferViews") && root["bufferViews"].is_array()) {
            for (size_t v = 0; v < root["bufferViews"].size(); v++) {
                const uint8_t* bytes = nullptr;
                size_t size = 0, stride = 0;
                if (!doc.viewData(v, bytes, size, stride, why)) {
                    error = "The model's file could not be read: " + why;
                    return false;
                }
                vcAlign4(bin);
                GltfJson view = {{"buffer", 0}, {"byteOffset", bin.size()}, {"byteLength", size}};
                if (stride) view["byteStride"] = stride;
                if (root["bufferViews"][v].contains("target")) view["target"] = root["bufferViews"][v]["target"];
                bin.insert(bin.end(), bytes, bytes + size);
                root["bufferViews"][v] = std::move(view);
            }
        } else {
            root["bufferViews"] = GltfJson::array();
        }
        if (!root.contains("accessors")) root["accessors"] = GltfJson::array();
        vcRemoveExtension(root, "extensionsUsed", "EXT_meshopt_compression");
        vcRemoveExtension(root, "extensionsRequired", "EXT_meshopt_compression");
        vcRemoveExtension(root, "extensionsUsed", "KHR_meshopt_compression");
        vcRemoveExtension(root, "extensionsRequired", "KHR_meshopt_compression");

        // the import's Scale Factor is in the painted positions, not in the file's (read only when the orders differ)
        auto scaleOf = [&]() {
            ModelImportSettings settings;
            return modelSettingsOf(*project, model.filename.path, settings) ? settings.resolve(ModelFamily::Desktop, project->getModelSettings()).scaleFactor : 1.0f;
        };
        const std::vector<vc::TargetKey> merged = vcMergedFileKeys(root);
        // the meshes several nodes draw: a painted node gets its own copy
        std::map<size_t, int> meshUsers;
        if (root.contains("nodes")) {
            for (const GltfJson& node : root["nodes"]) {
                size_t mesh = 0;
                if (GltfDocument::getIndex(node, "mesh", mesh)) meshUsers[mesh]++;
            }
        }
        std::map<int, size_t> copiedFor;   // node -> its mesh copy
        for (const vc::TargetData& target : data.targets) {
            const std::string where = target.key.describe();
            vc::TargetKey key = target.key;
            if (key.submesh >= 0) {
                if ((size_t)key.submesh >= merged.size()) {
                    error = where + " is not a primitive of the model's file: the file changed since it was painted. Open and save the scene, then export.";
                    return false;
                }
                key = merged[(size_t)key.submesh];
            }
            if (key.node < 0 || !root.contains("nodes") || (size_t)key.node >= root["nodes"].size()) {
                error = where + " is not a node of the model's file: the file changed since it was painted. Open and save the scene, then export.";
                return false;
            }
            GltfJson& node = root["nodes"][(size_t)key.node];
            size_t mesh = 0;
            if (!GltfDocument::getIndex(node, "mesh", mesh) || mesh >= root["meshes"].size()) {
                error = where + " draws no mesh in the model's file.";
                return false;
            }
            if (meshUsers[mesh] > 1 && !copiedFor.count(key.node)) {
                root["meshes"].push_back(root["meshes"][mesh]);
                copiedFor[key.node] = root["meshes"].size() - 1;
                node["mesh"] = root["meshes"].size() - 1;
            }
            if (copiedFor.count(key.node)) mesh = copiedFor[key.node];
            GltfJson& primitives = root["meshes"][mesh]["primitives"];
            if (key.primitive < 0 || (size_t)key.primitive >= primitives.size()) {
                error = where + " is not a primitive of the model's file.";
                return false;
            }
            GltfJson& primitive = primitives[(size_t)key.primitive];

            const std::shared_ptr<const vc::MeshView> view = vc::sceneMeshView(scene, entity, target.key);
            if (!view || view->fingerprint() != target.fingerprint || view->vertexCount() != target.base.size()) {
                error = where + " of '" + name + "' was painted on another version of its mesh: open the scene and save it (the colors are transferred), then export.";
                return false;
            }
            VcFileMap map;
            if (!vcMapFile(doc, primitive, *view, target, scaleOf, map, why)) {
                error = where + " of '" + name + "' was painted in its import's vertex order, not the file's, and does not map back to the file's " +
                        key.describe() + ": " + why + ". Painting cooks the model again in the file's order and moves the colors onto it: bake again "
                        "once read_console shows vertex_colors_remapped for '" + name + "'. If none comes, the file changed since it was painted: open "
                        "and save the scene, then bake.";
                return false;
            }

            const vc::SplitResult split = options.splitHardEdges && target.hasOverrides() ? vc::buildSplit(target, *view, {}) : vc::SplitResult();
            if (split.split) {
                // the split's vertices copy file vertices (its triangles are the painted mesh's order)
                std::vector<uint32_t> sourceVertex = split.sourceVertex;
                if (!map.identity())
                    for (uint32_t& v : sourceVertex) v = map.file[v];
                GltfJson attributes = GltfJson::object();
                for (auto it = primitive["attributes"].begin(); it != primitive["attributes"].end(); ++it) {
                    if (it.key() == "COLOR_0") continue;
                    size_t created = 0;
                    if (!vcRemapAccessor(doc, root, bin, it.value().get<size_t>(), sourceVertex, created, why)) {
                        error = where + ": " + why;
                        return false;
                    }
                    attributes[it.key()] = created;
                }
                primitive["attributes"] = std::move(attributes);
                if (primitive.contains("targets") && primitive["targets"].is_array()) {
                    for (GltfJson& morph : primitive["targets"]) {
                        for (auto it = morph.begin(); it != morph.end(); ++it) {
                            size_t created = 0;
                            if (!vcRemapAccessor(doc, root, bin, it.value().get<size_t>(), sourceVertex, created, why)) {
                                error = where + ": " + why;
                                return false;
                            }
                            it.value() = created;
                        }
                    }
                }
                primitive["indices"] = vcIndexAccessor(root, bin, split.indices, split.values.size());
                // levels over the old vertices no longer fit
                if (primitive.contains("extensions") && primitive["extensions"].is_object()) primitive["extensions"].erase("JE_mesh_lods");
            }
            std::vector<Vector4> fileValues;
            if (!split.split && !map.identity()) {
                // a welded vertex's value goes to every file vertex it merged
                fileValues.reserve(map.painted.size());
                for (uint32_t v : map.painted) fileValues.push_back(target.base[v]);
            }
            primitive["attributes"]["COLOR_0"] = vcColorAccessor(root, bin, split.split ? split.values : map.identity() ? target.base : fileValues, data.format);
        }

        // one buffer, in the GLB; images beside the old file stay reachable from the new one
        root["buffers"] = GltfJson::array({GltfJson{{"byteLength", bin.size()}}});
        if (root.contains("images") && root["images"].is_array()) {
            for (GltfJson& image : root["images"]) {
                if (!image.contains("uri") || !image["uri"].is_string()) continue;
                const std::string uri = image["uri"].get<std::string>();
                if (uri.rfind("data:", 0) == 0) continue;
                const fs::path file = (source.parent_path() / FileUtils::pathFromUtf8(uri)).lexically_normal();
                image["uri"] = file.lexically_relative(destination.parent_path()).generic_string();
            }
        }
        glb = GltfDocument::writeGlb(root, bin);
        return true;
    }

    // ---- a plain mesh (or an OBJ Model) written from its CPU geometry

    // a texture of the material as a glTF texture reference (null when it names no file)
    GltfJson vcTextureRef(Project* project, GltfJson& root, const Texture& texture, int texCoord, const fs::path& destination, std::map<std::string, size_t>& images) {
        if (texture.empty() || texture.isFramebuffer() || texture.getPath().empty()) return GltfJson();
        const std::string path = texture.getPath();
        auto found = images.find(path);
        if (found == images.end()) {
            fs::path file = FileUtils::pathFromUtf8(path);
            if (!file.is_absolute()) file = vcd::absoluteAssetPath(*project, path);
            root["images"].push_back({{"uri", file.lexically_normal().lexically_relative(destination.parent_path()).generic_string()}});
            root["textures"].push_back({{"source", root["images"].size() - 1}});
            found = images.emplace(path, root["textures"].size() - 1).first;
        }
        GltfJson ref = {{"index", found->second}};
        if (texCoord > 0) ref["texCoord"] = texCoord;
        return ref;
    }

    // the metallic-roughness part of the engine's material (factors, the five maps, alpha, culling)
    GltfJson vcMaterial(Project* project, GltfJson& root, const Material& material, bool faceCulling, const std::string& name, const fs::path& destination,
                    std::map<std::string, size_t>& images) {
        const Vector4& base = material.baseColorFactor;
        GltfJson pbr = {{"baseColorFactor", {base.x, base.y, base.z, base.w}}, {"metallicFactor", material.metallicFactor}, {"roughnessFactor", material.roughnessFactor}};
        GltfJson out = {{"name", name}};
        if (GltfJson ref = vcTextureRef(project, root, material.baseColorTexture, material.baseColorTexCoord, destination, images); !ref.is_null()) pbr["baseColorTexture"] = ref;
        if (GltfJson ref = vcTextureRef(project, root, material.metallicRoughnessTexture, material.metallicRoughnessTexCoord, destination, images); !ref.is_null())
            pbr["metallicRoughnessTexture"] = ref;
        out["pbrMetallicRoughness"] = pbr;
        if (GltfJson ref = vcTextureRef(project, root, material.normalTexture, material.normalTexCoord, destination, images); !ref.is_null()) out["normalTexture"] = ref;
        if (GltfJson ref = vcTextureRef(project, root, material.occlusionTexture, material.occlusionTexCoord, destination, images); !ref.is_null()) out["occlusionTexture"] = ref;
        if (GltfJson ref = vcTextureRef(project, root, material.emissiveTexture, material.emissiveTexCoord, destination, images); !ref.is_null()) out["emissiveTexture"] = ref;
        const Vector3& emissive = material.emissiveFactor;
        if (emissive.x != 0.0f || emissive.y != 0.0f || emissive.z != 0.0f) out["emissiveFactor"] = {emissive.x, emissive.y, emissive.z};
        if (material.alphaMode == MaterialAlphaMode::MASK) {
            out["alphaMode"] = "MASK";
            out["alphaCutoff"] = material.alphaCutoff;
        } else if (material.alphaMode == MaterialAlphaMode::BLEND) {
            out["alphaMode"] = "BLEND";
        }
        if (!faceCulling || material.cullMode == MaterialCullMode::OFF) out["doubleSided"] = true;
        return out;
    }

    bool vcBuildMeshFile(Project* project, Scene* scene, Entity entity, const vc::Data& data, const ExportModelOptions& options, const fs::path& destination,
                         std::vector<uint8_t>& glb, std::string& error) {
        const std::string name = scene->getEntityName(entity);
        GltfJson root = {{"asset", {{"version", "2.0"}, {"generator", "JasperEngine Export as Model"}}}, {"bufferViews", GltfJson::array()}, {"accessors", GltfJson::array()},
                     {"materials", GltfJson::array()}, {"images", GltfJson::array()}, {"textures", GltfJson::array()}};
        std::vector<uint8_t> bin;
        std::map<std::string, size_t> images;
        GltfJson primitives = GltfJson::array();
        for (const vc::SceneTarget& info : vc::sceneTargets(scene, entity)) {
            const std::string where = info.key.describe();
            const std::shared_ptr<const vc::MeshView> view = vc::sceneMeshView(scene, entity, info.key);
            const Material* material = vc::sceneTargetMaterial(scene, info);
            if (!view || !material) {
                error = where + " of '" + name + "' has no geometry loaded: wait for it to load, then export.";
                return false;
            }
            const vc::TargetData* target = data.find(info.key);
            if (target && (view->fingerprint() != target->fingerprint || view->vertexCount() != target->base.size())) {
                error = where + " of '" + name + "' was painted on another version of its mesh: open the scene and save it (the colors are transferred), then export.";
                return false;
            }
            const vc::SplitResult split = target && options.splitHardEdges && target->hasOverrides() ? vc::buildSplit(*target, *view, {}) : vc::SplitResult();
            std::vector<uint32_t> identity;
            if (!split.split) {
                identity.resize(view->vertexCount());
                for (uint32_t v = 0; v < view->vertexCount(); v++) identity[v] = v;
            }
            const std::vector<uint32_t>& source = split.split ? split.sourceVertex : identity;
            auto gather = [&](const auto& values, auto&& write) {
                for (uint32_t v : source) write(values[v]);
            };
            std::vector<float> positions, normals, uv0, uv1;
            gather(view->positions, [&](const Vector3& p) { positions.insert(positions.end(), {p.x, p.y, p.z}); });
            GltfJson attributes = {{"POSITION", vcFloatAccessor(root, bin, positions.data(), source.size(), 3, true)}};
            if (view->normals.size() == view->vertexCount()) {
                gather(view->normals, [&](const Vector3& n) { normals.insert(normals.end(), {n.x, n.y, n.z}); });
                attributes["NORMAL"] = vcFloatAccessor(root, bin, normals.data(), source.size(), 3, false);
            }
            if (view->uv0.size() == view->vertexCount()) {
                gather(view->uv0, [&](const Vector2& t) { uv0.insert(uv0.end(), {t.x, t.y}); });
                attributes["TEXCOORD_0"] = vcFloatAccessor(root, bin, uv0.data(), source.size(), 2, false);
            }
            if (view->uv1.size() == view->vertexCount()) {
                gather(view->uv1, [&](const Vector2& t) { uv1.insert(uv1.end(), {t.x, t.y}); });
                attributes["TEXCOORD_1"] = vcFloatAccessor(root, bin, uv1.data(), source.size(), 2, false);
            }
            // the paint, else the mesh's own colors
            if (target) {
                attributes["COLOR_0"] = vcColorAccessor(root, bin, split.split ? split.values : target->base, data.format);
            } else if (view->assetColors.size() == view->vertexCount()) {
                attributes["COLOR_0"] = vcColorAccessor(root, bin, view->assetColors, vc::Format::RGBA16F);
            }
            const std::string materialName = info.material.empty() ? "Submesh " + std::to_string(info.submesh) : info.material;
            root["materials"].push_back(vcMaterial(project, root, *material, info.faceCulling, materialName, destination, images));
            primitives.push_back({{"attributes", attributes},
                                  {"indices", vcIndexAccessor(root, bin, split.split ? split.indices : view->indices, source.size())},
                                  {"material", root["materials"].size() - 1}});
        }
        if (primitives.empty()) {
            error = "'" + name + "' has no mesh loaded to export: wait for it to load, then export.";
            return false;
        }
        // the loader reverses a node's primitives into submeshes: written last to first, submesh i
        // of the new Model is submesh i of this mesh
        std::reverse(primitives.begin(), primitives.end());
        root["meshes"] = GltfJson::array({GltfJson{{"name", name}, {"primitives", primitives}}});
        root["nodes"] = GltfJson::array({GltfJson{{"name", name}, {"mesh", 0}}});
        root["scenes"] = GltfJson::array({GltfJson{{"nodes", {0}}}});
        root["scene"] = 0;
        if (root["images"].empty()) {
            root.erase("images");
            root.erase("textures");
        }
        root["buffers"] = GltfJson::array({GltfJson{{"byteLength", bin.size()}}});
        glb = GltfDocument::writeGlb(root, bin);
        return true;
    }

}

bool exportAsModel(Project* project, uint32_t sceneId, Entity entity, const ExportModelOptions& options, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    Scene* scene = vcd::sceneOf(project, sceneId);
    if (!scene || !scene->isEntityCreated(entity)) return fail("The GameObject does not exist.");
    const ModelComponent* model = scene->findComponent<ModelComponent>(entity);
    const std::string name = CommandNames::entity(project, sceneId, entity);
    std::string why;
    if (!canPaint(project, sceneId, entity, &why)) return fail(why);
    const std::shared_ptr<vc::Data> data = vcd::resolve(project, sceneId, entity, error);
    if (!data) return error && !error->empty() ? false : fail(name + " has no vertex colors to export: paint it first.");
    if (data->targets.empty()) return fail(name + " has no painted mesh to export: paint it first.");

    // a Model's glTF is written again; a plain mesh, or a Model of an OBJ, from its geometry
    const bool modelFile = model && !model->filename.path.empty() && FileUtils::pathFromUtf8(model->filename.path).extension() != ".obj";
    const VertexColorsComponent* component = vcd::componentOf(project, sceneId, entity);
    std::string relative = options.path;
    if (relative.empty()) {
        relative = model && !model->filename.path.empty()
                       ? vcDefaultPath(model->filename.path, scene->getEntityName(entity))
                       : (FileUtils::pathFromUtf8(component->data.path).parent_path() / FileUtils::pathFromUtf8(vcSafeName(scene->getEntityName(entity)) + ".glb")).generic_string();
    }
    if (FileUtils::pathFromUtf8(relative).extension() != ".glb") return fail("path: Export as Model writes a binary glTF; end the name with .glb.");
    const fs::path destination = vcd::absoluteAssetPath(*project, relative);
    if (!project->isInsideAssetsPath(destination)) return fail("path: '" + relative + "' is outside the project's assets.");
    std::error_code ec;
    if (fs::exists(destination, ec)) return fail("path: '" + relative + "' exists already; choose another name.");

    std::vector<uint8_t> glb;
    const bool built = modelFile ? vcRewriteModelFile(project, scene, entity, *model, *data, options, destination, glb, why)
                                 : vcBuildMeshFile(project, scene, entity, *data, options, destination, glb, why);
    if (!built) return fail(why);
    fs::create_directories(destination.parent_path(), ec);
    {
        ScopedExpectedWrite expected(destination);
        const io::WriteResult written = io::writeFileAtomic(destination, std::string_view(reinterpret_cast<const char*>(glb.data()), glb.size()));
        if (!written.ok()) return fail("Could not write '" + relative + "': " + io::describeWriteError(written));
    }
    AssetDatabase& database = project->getAssetDatabase();
    if (database.getAssetGuid(destination).isNull()) project->onAssetFilesChanged(database.importAssets(destination));
    if (!options.replaceInScene) return true;

    // the new file in the Model's place and the paint it carries off the GameObject: one step
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    auto rollback = [&](const std::string& why) {
        while (history->position() > mark && history->canUndo() && history->undo()) {}
        return fail("'" + relative + "' was written, but " + why + "; it stays on disk.");
    };
    if (modelFile) {
        LatticeBakeCmd::ModelChange change;
        change.entity = entity;
        change.filename = relative;
        if (!history->addCommandNoMerge(new LatticeBakeCmd(project, sceneId, {change}, {}))) return rollback("the Model could not load it");
        if (!history->addCommandNoMerge(new RemoveComponentCmd(project, sceneId, entity, ComponentType::VertexColorsComponent)))
            return rollback("the Vertex Colors component could not be removed");
    } else {
        // the plain mesh leaves with its geometry (an undo puts it back) and a Model of the file comes
        if (!history->addCommandNoMerge(new RemoveComponentCmd(project, sceneId, entity, ComponentType::VertexColorsComponent)))
            return rollback("the Vertex Colors component could not be removed");
        if (!history->addCommandNoMerge(new RemoveComponentCmd(project, sceneId, entity, ComponentType::MeshComponent)))
            return rollback("the Mesh could not be removed");
        if (!history->addCommandNoMerge(new AddComponentCmd(project, sceneId, entity, ComponentType::MeshComponent)) ||
            !history->addCommandNoMerge(new AddComponentCmd(project, sceneId, entity, ComponentType::ModelComponent)))
            return rollback("a Model could not be added");
        if (!history->addCommandNoMerge(new ModelLoadCmd(project, sceneId, entity, relative))) return rollback("the Model could not load it");
    }
    history->groupSince(mark, "Export as Model (" + name + ")");
    return true;
}

}  // namespace jasperengine::editor::vertexcolor
