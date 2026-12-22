// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ModelCooker.h"

#include "model/GltfDocument.h"
#include "model/LightmapUnwrap.h"
#include "model/ModelSourceDecode.h"

#include "pool/MeshLodPool.h"
#include "util/FileUtils.h"

#include "meshoptimizer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    using Json = GltfDocument::Json;

    // the vertex codec version KHR_meshopt_compression allows (EXT_ allows 0 only)
    constexpr int kVertexCodecVersion = 1;
    // the buffers a mesh is cooked into at most (players held 30 per mesh before components grew
    // their arrays; kept, as fewer buffers bind faster): the cook interleaves a mesh's streams
    // rather than split it into more buffers than that, or than the source had
    constexpr size_t kPlayerMeshBuffers = 30;
    // the extensions on a primitive whose data the cook knows how to keep
    const char* const KEPT_PRIMITIVE_EXTENSIONS[] = {"KHR_materials_variants", "JE_mesh_lods"};
    const char* const MESHOPT_NAMES[] = {"KHR_meshopt_compression", "EXT_meshopt_compression"};
    // the steepest edge the faceted check counts as soft (Unity's default Smoothing Angle): a fixed
    // angle, so the record stays a function of the cache key (which has no angle under Normals Import)
    constexpr float kFacetedAngle = 60.0f;

    size_t align4(size_t value){ return (value + 3) & ~size_t(3); }

    std::string meshLabel(const Json& root, size_t mesh, size_t primitive){
        std::string name;
        if (const Json* meshes = GltfDocument::arrayOf(root, "meshes"); meshes && mesh < meshes->size())
            name = (*meshes)[mesh].value("name", std::string());
        if (name.empty())
            name = "mesh " + std::to_string(mesh);
        return name + "/" + std::to_string(primitive);
    }

    float componentValue(const uint8_t* p, int componentType, bool normalized){
        switch (componentType){
            case gltf::BYTE: { int8_t v; std::memcpy(&v, p, 1); return normalized ? std::max((float)v / 127.0f, -1.0f) : (float)v; }
            case gltf::UNSIGNED_BYTE: return normalized ? (float)*p / 255.0f : (float)*p;
            case gltf::SHORT: { int16_t v; std::memcpy(&v, p, 2); return normalized ? std::max((float)v / 32767.0f, -1.0f) : (float)v; }
            case gltf::UNSIGNED_SHORT: { uint16_t v; std::memcpy(&v, p, 2); return normalized ? (float)v / 65535.0f : (float)v; }
            case gltf::UNSIGNED_INT: { uint32_t v; std::memcpy(&v, p, 4); return (float)v; }
            default: { float v; std::memcpy(&v, p, 4); return v; }
        }
    }

    std::vector<float> floatsOf(const std::vector<uint8_t>& data, const GltfAccessorLayout& layout){
        const size_t size = (size_t)gltf::componentSize(layout.componentType);
        std::vector<float> out(layout.count * (size_t)layout.components);
        for (size_t i = 0; i < out.size(); i++)
            out[i] = componentValue(data.data() + i * size, layout.componentType, layout.normalized);
        return out;
    }

    // a JSON member that names a bufferView from somewhere the cook does not rewrite
    std::string foreignViewReference(const Json& node, const std::string& path){
        if (node.is_object()){
            for (auto it = node.begin(); it != node.end(); ++it){
                const std::string child = path + "/" + it.key();
                // the members the cook rewrites itself
                if (path.empty() && (it.key() == "bufferViews" || it.key() == "buffers" || it.key() == "accessors"))
                    continue;
                if (it.key() == "bufferView" && path.rfind("/images/", 0) == 0 && std::count(path.begin(), path.end(), '/') == 2)
                    continue;
                if (it.key() == "bufferView")
                    return child;
                const std::string inner = foreignViewReference(*it, child);
                if (!inner.empty())
                    return inner;
            }
        }else if (node.is_array()){
            for (size_t i = 0; i < node.size(); i++){
                const std::string inner = foreignViewReference(node[i], path + "/" + std::to_string(i));
                if (!inner.empty())
                    return inner;
            }
        }
        return {};
    }

    // what the model's order invariant (R9) compares: the node graph, each mesh's primitives
    // and their materials, materials, skins, animations and scenes
    std::string structureSignature(const Json& root){
        std::string out;
        auto sizeOf = [&](const char* key){
            const Json* list = GltfDocument::arrayOf(root, key);
            return list ? list->size() : 0;
        };
        out += "nodes " + std::to_string(sizeOf("nodes")) + ";";
        if (const Json* nodes = GltfDocument::arrayOf(root, "nodes")){
            for (const Json& node : *nodes){
                out += node.value("name", std::string()) + "|" + (node.contains("mesh") ? node["mesh"].dump() : "-") + "|" +
                       (node.contains("skin") ? node["skin"].dump() : "-") + "|" + (node.contains("children") ? node["children"].dump() : "-") + ";";
            }
        }
        out += "meshes " + std::to_string(sizeOf("meshes")) + ";";
        if (const Json* meshes = GltfDocument::arrayOf(root, "meshes")){
            for (const Json& mesh : *meshes){
                const Json primitives = mesh.value("primitives", Json::array());
                out += std::to_string(primitives.size()) + ":";
                for (const Json& primitive : primitives)
                    out += (primitive.contains("material") ? primitive["material"].dump() : "-") + "," +
                           std::to_string(primitive.value("targets", Json::array()).size()) + ",";
                out += ";";
            }
        }
        out += "materials " + std::to_string(sizeOf("materials")) + ";skins " + std::to_string(sizeOf("skins")) + ";";
        out += "animations " + std::to_string(sizeOf("animations")) + ";";
        if (const Json* animations = GltfDocument::arrayOf(root, "animations")){
            for (const Json& animation : *animations)
                out += animation.value("name", std::string()) + ":" + std::to_string(animation.value("channels", Json::array()).size()) +
                       "," + std::to_string(animation.value("samplers", Json::array()).size()) + ";";
        }
        out += "scenes " + std::to_string(sizeOf("scenes")) + (root.contains("scene") ? root["scene"].dump() : "-");
        return out;
    }

    void removeExtension(Json& root, const char* key, const std::string& name){
        auto it = root.find(key);
        if (it == root.end() || !it->is_array())
            return;
        Json kept = Json::array();
        for (const Json& item : *it)
            if (!(item.is_string() && item.get<std::string>() == name))
                kept.push_back(item);
        if (kept.empty())
            root.erase(key);
        else
            *it = kept;
    }

    void addExtension(Json& root, const char* key, const std::string& name){
        if (!root.contains(key) || !root[key].is_array())
            root[key] = Json::array();
        for (const Json& item : root[key])
            if (item.is_string() && item.get<std::string>() == name)
                return;
        root[key].push_back(name);
    }

    // the custom attribute an FBX import numbers its smoothing groups with (GlbBuilder)
    constexpr const char* kSmoothingGroupSemantic = "_SMOOTHING_GROUP";

    // Normals Calculate with an explicit weighting (spec S94 F43), per corner of `corners` (a
    // triangle list over the vertices): a corner's normal sums the faces that share its smoothed
    // vertex, each weighted by its area (and its angle there, Area And Angle). The smoothed vertex
    // is the corner's smoothing group when `groups` is given, else the corners around one
    // position joined across the edges whose faces bend less than the crease.
    std::vector<float> calculateNormals(const std::vector<uint32_t>& corners, const std::vector<float>& positions, float creaseRadians,
                                        NormalsWeighting weighting, const std::vector<float>* groups){
        const size_t faceCount = corners.size() / 3;
        std::vector<float> faceNormals(faceCount * 3, 0.0f), areas(faceCount, 0.0f), angles(corners.size(), 0.0f);
        auto at = [&](uint32_t v, int c){ return positions[(size_t)v * 3 + (size_t)c]; };
        for (size_t f = 0; f < faceCount; f++){
            float p[3][3];
            for (int k = 0; k < 3; k++)
                for (int c = 0; c < 3; c++)
                    p[k][c] = at(corners[f * 3 + (size_t)k], c);
            const float e1[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
            const float e2[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
            const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            areas[f] = 0.5f * length;
            for (int c = 0; c < 3 && length > 0.0f; c++)
                faceNormals[f * 3 + (size_t)c] = n[c] / length;
            for (int k = 0; k < 3; k++){
                const float* a = p[k];
                const float* b = p[(k + 1) % 3];
                const float* d = p[(k + 2) % 3];
                const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
                const float w[3] = {d[0] - a[0], d[1] - a[1], d[2] - a[2]};
                const float lu = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
                const float lw = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
                const float cosine = lu > 0.0f && lw > 0.0f ? (u[0] * w[0] + u[1] * w[1] + u[2] * w[2]) / (lu * lw) : 1.0f;
                angles[f * 3 + (size_t)k] = std::acos(std::clamp(cosine, -1.0f, 1.0f));
            }
        }
        std::vector<uint32_t> parent(corners.size());
        for (uint32_t i = 0; i < parent.size(); i++)
            parent[i] = i;
        auto find = [&](uint32_t i){
            while (parent[i] != i){
                parent[i] = parent[parent[i]];
                i = parent[i];
            }
            return i;
        };
        auto unite = [&](uint32_t a, uint32_t b){
            a = find(a);
            b = find(b);
            if (a != b) parent[std::max(a, b)] = std::min(a, b);
        };
        if (groups){
            std::map<float, uint32_t> first;
            for (uint32_t c = 0; c < corners.size(); c++){
                auto [it, added] = first.emplace((*groups)[corners[c]], c);
                if (!added) unite(c, it->second);
            }
        }else{
            // corners at one position share a welded id; an edge is a pair of them
            std::map<std::array<float, 3>, uint32_t> weldOf;
            std::vector<uint32_t> weld(corners.size());
            for (size_t c = 0; c < corners.size(); c++)
                weld[c] = weldOf.emplace(std::array<float, 3>{at(corners[c], 0), at(corners[c], 1), at(corners[c], 2)}, (uint32_t)weldOf.size()).first->second;
            std::map<std::pair<uint32_t, uint32_t>, std::vector<std::pair<uint32_t, uint32_t>>> edges;   // -> (corner at first, corner at second)
            for (size_t f = 0; f < faceCount; f++){
                for (int k = 0; k < 3; k++){
                    uint32_t a = (uint32_t)(f * 3 + (size_t)k), b = (uint32_t)(f * 3 + (size_t)((k + 1) % 3));
                    if (weld[a] == weld[b]) continue;
                    if (weld[a] > weld[b]) std::swap(a, b);
                    edges[{weld[a], weld[b]}].push_back({a, b});
                }
            }
            const float cutoff = std::cos(creaseRadians);
            for (const auto& [edge, sides] : edges){
                for (size_t i = 0; i < sides.size(); i++){
                    for (size_t j = i + 1; j < sides.size(); j++){
                        const float* ni = &faceNormals[(sides[i].first / 3) * 3];
                        const float* nj = &faceNormals[(sides[j].first / 3) * 3];
                        if (ni[0] * nj[0] + ni[1] * nj[1] + ni[2] * nj[2] < cutoff) continue;
                        unite(sides[i].first, sides[j].first);
                        unite(sides[i].second, sides[j].second);
                    }
                }
            }
        }
        std::vector<float> sums(corners.size() * 3, 0.0f);
        for (uint32_t c = 0; c < corners.size(); c++){
            const size_t f = c / 3;
            const float weight = areas[f] * (weighting == NormalsWeighting::AreaAndAngle ? angles[c] : 1.0f);
            float* sum = &sums[(size_t)find(c) * 3];
            for (int k = 0; k < 3; k++)
                sum[k] += faceNormals[f * 3 + (size_t)k] * weight;
        }
        std::vector<float> out(corners.size() * 3, 0.0f);
        for (uint32_t c = 0; c < corners.size(); c++){
            const float* sum = &sums[(size_t)find(c) * 3];
            float length = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
            const float* source = sum;
            if (length <= 0.0f){
                // a degenerate face alone: its own normal (none: up)
                source = &faceNormals[(c / 3) * 3];
                length = std::sqrt(source[0] * source[0] + source[1] * source[1] + source[2] * source[2]);
            }
            if (length > 0.0f){
                for (int k = 0; k < 3; k++) out[(size_t)c * 3 + (size_t)k] = source[k] / length;
            }else{
                out[(size_t)c * 3 + 1] = 1.0f;
            }
        }
        return out;
    }

    struct Primitive {
        size_t mesh = 0, index = 0;
        int mode = 4;
        std::optional<size_t> indices;
        std::vector<std::pair<std::string, size_t>> attributes;     // sorted by semantic
        std::vector<std::vector<std::pair<std::string, size_t>>> targets;
        bool blended = false;
        bool painted = false;           // V1 R9: its vertex and triangle order is its vertex colors'
        std::string foreignExtension;
        int group = -1;
        // the cook's
        std::vector<uint32_t> list;                 // LOD 0's indices, when indexed
        bool indexed = false;
        bool newIndices = false;                    // indices made by the cook (an unindexed source)
        size_t indexAccessor = 0;
        int indexType = gltf::UNSIGNED_SHORT;
        std::vector<std::pair<std::vector<uint32_t>, float>> lods;  // indices, error
        std::vector<double> lodDeviation;
        std::vector<float> lodCoverage;             // MSFT_screencoverage of a level, -1 without
        // MSFT_lod's lower levels folded into this primitive's vertices (R4): their indices over
        // them, and the screen coverage each switches at (-1 when the file gives none)
        std::vector<std::vector<uint32_t>> authored;
        std::vector<float> authoredCoverage;
        // MSFT_lod's levels whose attributes differ: their triangle counts, the generated levels' targets
        std::vector<long long> lodTargets;
    };

    struct Stream {
        std::string semantic;
        int target = -1;                // -1: the primitive's own attribute
        size_t accessor = 0;
        GltfAccessorLayout layout;
        std::vector<uint8_t> data;      // count * elementSize, as it will be stored (before a filter)
        std::string filter = "NONE";
        std::vector<uint8_t> encoded;   // the filter's encoding (the codec's input) when filtered
        bool quantized = false;         // a lossy level changed its values
        bool newAccessor = false;       // made by the cook (Normals and Tangents Calculate, Generate Lightmap UVs)
        bool lightmap = false;          // Generate Lightmap UVs' TEXCOORD_1: 16 bits at every level (S105 R17)
    };

    // Generate Lightmap UVs' set of a primitive, per corner of its lists as the source has them
    struct PrimitiveLightmap {
        std::vector<float> lod0;                    // two floats per index of LOD 0
        std::vector<std::vector<float>> authored;   // per folded MSFT_lod level
    };

    struct Group {
        std::vector<size_t> primitives;
        std::vector<Stream> streams;
        size_t vertexCount = 0;
        bool locked = false;
        std::string lockReason;
    };

    // one output bufferView
    struct View {
        enum Kind { Vertex, Index, Lod, Other, Image } kind = Other;
        std::vector<size_t> accessors;  // in it, with their byte offsets
        std::vector<size_t> offsets;
        size_t stride = 0;              // element stride (vertex and other views)
        int target = 0;
        std::string filter = "NONE";
        std::vector<uint8_t> data;      // what the view holds once decoded
        std::vector<uint8_t> codecInput;// what the codec encodes (the filter's encoding), when it differs
        size_t count = 0;               // elements (vertex, other) or indices (index, lod)
        bool triangles = true;
        size_t mesh = SIZE_MAX;         // the mesh whose draws read it
    };

    class Cook {
    public:
        Cook(const ModelCookRequest& request, ModelCookRecord& record, const std::function<bool()>& cancelled):
            request(request), settings(request.settings), record(record), cancelled(cancelled) {}

        bool run(std::vector<uint8_t>& glb, std::string& error);

    private:
        const ModelCookRequest& request;
        const ResolvedModelSettings& settings;
        ModelCookRecord& record;
        const std::function<bool()>& cancelled;
        GltfDocument doc;
        std::vector<Primitive> primitives;
        std::vector<Group> groups;
        // per accessor: its uses
        std::vector<std::set<int>> vertexGroups;    // the groups reading it as a vertex stream
        std::vector<bool> indexUse;
        std::vector<bool> otherUse;
        std::vector<int> indexGroup;                // the group whose primitives read it as indices (-2: several)
        size_t sourceAccessors = 0;
        long long dedupeRemoved = 0;
        long long dedupeBefore = 0;
        // folded and target levels by (mesh, primitive), until collect() makes the primitives
        std::map<std::pair<size_t, size_t>, std::vector<std::pair<std::vector<uint32_t>, float>>> foldedLevels;
        // each folded base primitive's level meshes, in its levels' order: their primitives are
        // not cooked, and end up drawing from the base's vertices and its level's indices
        std::map<std::pair<size_t, size_t>, std::vector<size_t>> foldedFrom;
        std::set<std::pair<size_t, size_t>> foldedPrimitives;
        std::map<std::pair<size_t, size_t>, std::vector<long long>> targetLevels;
        // the accessors of the attributes the cook removed (dropStreams)
        std::set<size_t> dropped;
        bool smoothingGroupsNoted = false;
        // Generate Lightmap UVs, by primitive (an index into primitives)
        std::map<size_t, PrimitiveLightmap> lightmaps;
        // each mesh's triangles as corners (positions, and normals while every primitive has
        // them) for the Model Audit's surface checks, read before any pass changes them
        struct SurfaceSoup {
            std::vector<float> positions, normals;
            bool hasNormals = true;
        };
        std::map<size_t, SurfaceSoup> surfaces;
        // Scale Factor: the accessors outside the vertex streams that hold positions (inverse
        // binds: their translations; translation keys: every value)
        std::map<size_t, bool> scaledAccessors;     // accessor -> a MAT4 (only its translation scales)
        bool scaleSkipNoted = false;

        bool isCancelled() const { return cancelled && cancelled(); }
        bool collect(std::string& error);
        void buildGroups();
        bool readGroup(Group& group, std::string& error);
        bool processGroup(Group& group, std::string& error);
        void collectSurface(const Group& group, const std::vector<std::vector<uint32_t>>& lists);
        // the same for a group the passes leave alone (its triangles as the file has them)
        void collectLockedSurface(const Group& group);
        void scaleNodes();
        void scaleStream(Stream& stream) const;
        void scaleOther(size_t accessor, std::vector<uint8_t>& data, const GltfAccessorLayout& layout);
        void measureSurfaces();
        void applyRemap(Group& group, std::vector<std::vector<uint32_t>*>& lists, const std::vector<uint32_t>& remap, size_t count);
        bool finishIndices(std::string& error);
        void quantize(Group& group);
        void settleIndexRotation(Group& group);
        bool foldAuthoredLods(const std::vector<GltfLodChain>& chains, std::string& error);
        void buildLods(Group& group);
        std::vector<float> positionsOf(const Group& group) const;
        // removes a vertex attribute (every morph target's too) from the group's primitives: its
        // accessors keep their indices and lose their bytes. Kept when something else reads it.
        void dropStreams(Group& group, const std::string& semantic);
        // what Normals None and Tangents None remove, before the passes
        void dropUnwanted(Group& group);
        // replaces (or adds) the group's `semantic` with one value per corner of `lists`, then
        // indexes every stream again (the corners that end up equal share a vertex)
        void setCornerStream(Group& group, std::vector<std::vector<uint32_t>>& lists, std::vector<std::vector<uint32_t>*>& listRefs,
                             const std::string& semantic, const std::vector<float>& values, int components);
        // what makes a material of the model read the second UV set, as an error ("" when none does)
        std::string secondSetClaim() const;
        // Generate Lightmap UVs (S105 R15): each mesh's LOD 0 unwrapped into one square
        bool unwrapLightmaps(std::string& error);
        // the group's TEXCOORD_1 from its unwrapped corners (every stream split where it seams)
        void applyLightmap(Group& group, std::vector<std::vector<uint32_t>>& lists, std::vector<std::vector<uint32_t>*>& listRefs,
                           const std::vector<std::pair<size_t, size_t>>& levelOf);
        // the levels of each mesh's TEXCOORD_1 as the source holds it, for the record
        void recordSecondUvLevels();
        ModelGeometryStats sourceStats(std::string& error);
        ModelGeometryStats outputStats(const std::vector<View>& views);
        bool assemble(std::vector<uint8_t>& bin, std::vector<View>& views, std::string& error);
        size_t addAccessor(Json accessor);
    };

    bool Cook::collect(std::string& error){
        Json& root = doc.json();
        const Json* accessors = GltfDocument::arrayOf(root, "accessors");
        sourceAccessors = accessors ? accessors->size() : 0;
        vertexGroups.assign(sourceAccessors, {});
        indexUse.assign(sourceAccessors, false);
        otherUse.assign(sourceAccessors, false);
        indexGroup.assign(sourceAccessors, -1);
        auto checkAccessor = [&](const Json& object, const char* key, const std::string& where, std::optional<size_t>& out) -> bool {
            if (!object.contains(key))
                return true;
            size_t value = 0;
            if (!GltfDocument::getIndex(object, key, value) || value >= sourceAccessors){
                error = where + " names an accessor that does not exist";
                return false;
            }
            out = value;
            return true;
        };
        // what the materials draw blended
        std::set<size_t> blendedMaterials;
        if (const Json* materials = GltfDocument::arrayOf(root, "materials"))
            for (size_t m = 0; m < materials->size(); m++)
                if ((*materials)[m].value("alphaMode", std::string()) == "BLEND")
                    blendedMaterials.insert(m);
        if (const Json* meshes = GltfDocument::arrayOf(root, "meshes")){
            for (size_t m = 0; m < meshes->size(); m++){
                const Json& mesh = (*meshes)[m];
                if (!mesh.contains("primitives") || !mesh["primitives"].is_array())
                    continue;
                for (size_t p = 0; p < mesh["primitives"].size(); p++){
                    const Json& primitive = mesh["primitives"][p];
                    const std::string where = request.assetPath + " " + meshLabel(root, m, p);
                    Primitive info;
                    info.mesh = m;
                    info.index = p;
                    info.mode = (int)primitive.value("mode", 4);
                    if (!checkAccessor(primitive, "indices", where, info.indices))
                        return false;
                    if (!primitive.contains("attributes") || !primitive["attributes"].is_object()){
                        error = where + " has no attributes";
                        return false;
                    }
                    for (auto it = primitive["attributes"].begin(); it != primitive["attributes"].end(); ++it){
                        std::optional<size_t> accessor;
                        if (!checkAccessor(primitive["attributes"], it.key().c_str(), where, accessor) || !accessor){
                            if (error.empty()) error = where + "'s " + it.key() + " is not an accessor";
                            return false;
                        }
                        info.attributes.push_back({it.key(), *accessor});
                    }
                    std::sort(info.attributes.begin(), info.attributes.end());
                    if (primitive.contains("targets") && primitive["targets"].is_array()){
                        for (const Json& target : primitive["targets"]){
                            std::vector<std::pair<std::string, size_t>> streams;
                            if (target.is_object()){
                                for (auto it = target.begin(); it != target.end(); ++it){
                                    std::optional<size_t> accessor;
                                    if (!checkAccessor(target, it.key().c_str(), where, accessor) || !accessor){
                                        if (error.empty()) error = where + "'s morph target " + it.key() + " is not an accessor";
                                        return false;
                                    }
                                    streams.push_back({it.key(), *accessor});
                                }
                            }
                            std::sort(streams.begin(), streams.end());
                            info.targets.push_back(std::move(streams));
                        }
                    }
                    size_t material = 0;
                    info.blended = (GltfDocument::getIndex(primitive, "material", material) && blendedMaterials.count(material)) ||
                                   request.blended.count({(int)m, (int)p}) || request.blended.count({-1, (int)p});
                    info.painted = request.painted.count({(int)m, (int)p}) || request.painted.count({-1, (int)p}) || request.painted.count({-1, -1});
                    if (primitive.contains("extensions") && primitive["extensions"].is_object()){
                        for (auto it = primitive["extensions"].begin(); it != primitive["extensions"].end(); ++it){
                            if (it.key() == "KHR_draco_mesh_compression"){
                                // takeDraco moved every decoded stream: one left was not decoded
                                error = request.assetPath + " " + meshLabel(root, m, p) + ": its Draco stream was not decoded";
                                return false;
                            }
                            if (std::find_if(std::begin(KEPT_PRIMITIVE_EXTENSIONS), std::end(KEPT_PRIMITIVE_EXTENSIONS),
                                             [&](const char* name){ return it.key() == name; }) == std::end(KEPT_PRIMITIVE_EXTENSIONS))
                                info.foreignExtension = it.key();
                        }
                    }
                    // a folded level is its base's now
                    if (foldedPrimitives.count({m, p}))
                        continue;
                    const auto folded = foldedLevels.find({m, p});
                    if (folded != foldedLevels.end()){
                        for (auto& [list, coverage] : folded->second){
                            info.authored.push_back(std::move(list));
                            info.authoredCoverage.push_back(coverage);
                        }
                    }
                    const auto targets = targetLevels.find({m, p});
                    if (targets != targetLevels.end())
                        info.lodTargets = targets->second;
                    primitives.push_back(std::move(info));
                }
            }
        }
        // the other users of accessors: skins, animations, instancing
        auto markOther = [&](const Json& object, const char* key){
            size_t value = 0;
            if (GltfDocument::getIndex(object, key, value) && value < sourceAccessors)
                otherUse[value] = true;
        };
        if (const Json* skins = GltfDocument::arrayOf(root, "skins"))
            for (const Json& skin : *skins)
                markOther(skin, "inverseBindMatrices");
        if (const Json* animations = GltfDocument::arrayOf(root, "animations"))
            for (const Json& animation : *animations)
                if (animation.contains("samplers") && animation["samplers"].is_array())
                    for (const Json& sampler : animation["samplers"]){
                        markOther(sampler, "input");
                        markOther(sampler, "output");
                    }
        if (const Json* nodes = GltfDocument::arrayOf(root, "nodes"))
            for (const Json& node : *nodes)
                if (node.contains("extensions") && node["extensions"].is_object() && node["extensions"].contains("EXT_mesh_gpu_instancing")){
                    const Json& instancing = node["extensions"]["EXT_mesh_gpu_instancing"];
                    if (instancing.contains("attributes") && instancing["attributes"].is_object())
                        for (auto it = instancing["attributes"].begin(); it != instancing["attributes"].end(); ++it){
                            size_t value = 0;
                            if (it->is_number() && GltfDocument::getIndex(instancing["attributes"], it.key().c_str(), value) && value < sourceAccessors)
                                otherUse[value] = true;
                        }
                }
        // a previous cook's levels of a cooked source: kept as they were
        for (const Primitive& primitive : primitives){
            const Json& json = root["meshes"][primitive.mesh]["primitives"][primitive.index];
            if (json.contains("extensions") && json["extensions"].contains("JE_mesh_lods") && json["extensions"]["JE_mesh_lods"].contains("levels"))
                for (const Json& level : json["extensions"]["JE_mesh_lods"]["levels"])
                    markOther(level, "indices");
        }
        return true;
    }

    void Cook::buildGroups(){
        std::map<std::string, int> byKey;
        for (size_t i = 0; i < primitives.size(); i++){
            Primitive& primitive = primitives[i];
            std::string key;
            for (const auto& [semantic, accessor] : primitive.attributes)
                key += semantic + "=" + std::to_string(accessor) + ";";
            for (size_t t = 0; t < primitive.targets.size(); t++)
                for (const auto& [semantic, accessor] : primitive.targets[t])
                    key += "t" + std::to_string(t) + ":" + semantic + "=" + std::to_string(accessor) + ";";
            auto [it, added] = byKey.emplace(key, (int)groups.size());
            if (added){
                Group group;
                for (const auto& [semantic, accessor] : primitive.attributes){
                    Stream stream;
                    stream.semantic = semantic;
                    stream.accessor = accessor;
                    group.streams.push_back(stream);
                }
                for (size_t t = 0; t < primitive.targets.size(); t++){
                    for (const auto& [semantic, accessor] : primitive.targets[t]){
                        Stream stream;
                        stream.semantic = semantic;
                        stream.target = (int)t;
                        stream.accessor = accessor;
                        group.streams.push_back(stream);
                    }
                }
                groups.push_back(std::move(group));
            }
            primitive.group = it->second;
            groups[(size_t)it->second].primitives.push_back(i);
        }
        for (size_t g = 0; g < groups.size(); g++){
            for (const Stream& stream : groups[g].streams)
                vertexGroups[stream.accessor].insert((int)g);
            for (size_t p : groups[g].primitives){
                if (!primitives[p].indices)
                    continue;
                const size_t accessor = *primitives[p].indices;
                indexUse[accessor] = true;
                indexGroup[accessor] = indexGroup[accessor] == -1 || indexGroup[accessor] == (int)g ? (int)g : -2;
            }
        }
        // a group whose data has other users keeps its vertex order (and its triangle order: an
        // index list shared with another group cannot follow this one's vertices)
        for (size_t g = 0; g < groups.size(); g++){
            Group& group = groups[g];
            auto lock = [&](const std::string& why){
                if (!group.locked){
                    group.locked = true;
                    group.lockReason = why;
                }
            };
            for (const Stream& stream : group.streams){
                if (vertexGroups[stream.accessor].size() > 1) lock("its vertices are shared with other primitives");
                if (otherUse[stream.accessor] || indexUse[stream.accessor]) lock("its vertices are read by something else");
            }
            for (size_t p : group.primitives){
                const Primitive& primitive = primitives[p];
                if (primitive.mode != 4) lock("it is not a triangle list");
                // its vertex colors key on the source's order (V1 R9, D11): no pass may move a vertex or a triangle
                if (primitive.painted) lock("it is painted with vertex colors");
                if (!primitive.foreignExtension.empty()) lock("it has the extension " + primitive.foreignExtension);
                if (primitive.indices && (indexGroup[*primitive.indices] == -2 || otherUse[*primitive.indices] ||
                                          !vertexGroups[*primitive.indices].empty()))
                    lock("its indices are shared with other primitives");
            }
            bool hasPosition = false;
            for (const Stream& stream : group.streams)
                hasPosition = hasPosition || (stream.semantic == "POSITION" && stream.target < 0);
            if (!hasPosition) lock("it has no POSITION");
        }
    }

    bool Cook::readGroup(Group& group, std::string& error){
        group.vertexCount = 0;
        for (Stream& stream : group.streams){
            if (!doc.readAccessorRaw(stream.accessor, stream.data, stream.layout, error))
                return false;
            if (stream.layout.elementSize > 256){
                error = "accessor " + std::to_string(stream.accessor) + " of " + request.assetPath + " is not a vertex attribute";
                return false;
            }
            if (stream.target < 0 && stream.semantic == "POSITION")
                group.vertexCount = stream.layout.count;
            if (stream.semantic == "POSITION")
                scaleStream(stream);
        }
        if (group.vertexCount == 0 && !group.streams.empty())
            group.vertexCount = group.streams[0].layout.count;
        for (const Stream& stream : group.streams){
            if (stream.layout.count != group.vertexCount && !group.locked){
                group.locked = true;
                group.lockReason = "its attributes have different counts";
            }
        }
        return true;
    }

    void Cook::applyRemap(Group& group, std::vector<std::vector<uint32_t>*>& lists, const std::vector<uint32_t>& remap, size_t count){
        for (Stream& stream : group.streams){
            std::vector<uint8_t> out(count * stream.layout.elementSize);
            meshopt_remapVertexBuffer(out.data(), stream.data.data(), group.vertexCount, stream.layout.elementSize, remap.data());
            stream.data.swap(out);
            stream.layout.count = count;
        }
        for (std::vector<uint32_t>* list : lists)
            meshopt_remapIndexBuffer(list->data(), list->data(), list->size(), remap.data());
        group.vertexCount = count;
    }

    std::vector<float> Cook::positionsOf(const Group& group) const{
        for (const Stream& stream : group.streams){
            if (stream.semantic != "POSITION" || stream.target >= 0 || stream.layout.components != 3)
                continue;
            if (stream.filter == "EXPONENTIAL"){
                // what the player decodes
                std::vector<uint8_t> decoded = stream.encoded;
                meshopt_decodeFilterExp(decoded.data(), stream.layout.count, 12);
                std::vector<float> out(stream.layout.count * 3);
                std::memcpy(out.data(), decoded.data(), out.size() * sizeof(float));
                return out;
            }
            return floatsOf(stream.data, stream.layout);
        }
        return {};
    }

    void Cook::dropStreams(Group& group, const std::string& semantic){
        Json& root = doc.json();
        for (auto it = group.streams.begin(); it != group.streams.end();){
            if (it->semantic != semantic || it->accessor >= sourceAccessors || otherUse[it->accessor] || indexUse[it->accessor]){
                ++it;
                continue;
            }
            dropped.insert(it->accessor);
            for (size_t p : group.primitives){
                Json& json = root["meshes"][primitives[p].mesh]["primitives"][primitives[p].index];
                if (it->target < 0) json["attributes"].erase(semantic);
                else if (json.contains("targets") && (size_t)it->target < json["targets"].size()) json["targets"][(size_t)it->target].erase(semantic);
            }
            it = group.streams.erase(it);
        }
    }

    void Cook::dropUnwanted(Group& group){
        if (settings.normals == ModelNormals::None){
            dropStreams(group, "NORMAL");
            dropStreams(group, "TANGENT");
        }else if (settings.tangents == ModelTangents::None){
            dropStreams(group, "TANGENT");
        }
    }

    void Cook::setCornerStream(Group& group, std::vector<std::vector<uint32_t>>& lists, std::vector<std::vector<uint32_t>*>& listRefs,
                               const std::string& semantic, const std::vector<float>& values, int components){
        std::vector<uint32_t> all;
        for (const std::vector<uint32_t>& list : lists)
            all.insert(all.end(), list.begin(), list.end());
        // every stream per corner
        for (Stream& stream : group.streams){
            std::vector<uint8_t> corners(all.size() * stream.layout.elementSize);
            for (size_t c = 0; c < all.size(); c++)
                std::memcpy(corners.data() + c * stream.layout.elementSize, stream.data.data() + (size_t)all[c] * stream.layout.elementSize,
                            stream.layout.elementSize);
            stream.data.swap(corners);
            stream.layout.count = all.size();
        }
        auto target = std::find_if(group.streams.begin(), group.streams.end(), [&](const Stream& s){ return s.semantic == semantic && s.target < 0; });
        if (target == group.streams.end()){
            Stream stream;
            stream.semantic = semantic;
            stream.newAccessor = true;
            group.streams.push_back(stream);
            target = group.streams.end() - 1;
        }
        target->layout.componentType = gltf::FLOAT;
        target->layout.components = components;
        target->layout.normalized = false;
        target->layout.count = all.size();
        target->layout.elementSize = (size_t)components * sizeof(float);
        target->data.resize(values.size() * sizeof(float));
        std::memcpy(target->data.data(), values.data(), target->data.size());
        group.vertexCount = all.size();
        size_t at = 0;
        for (std::vector<uint32_t>& list : lists){
            for (uint32_t& index : list)
                index = (uint32_t)at++;
        }
        std::vector<uint32_t> identity;
        for (const std::vector<uint32_t>& list : lists)
            identity.insert(identity.end(), list.begin(), list.end());
        std::vector<uint32_t> remap(group.vertexCount);
        std::vector<meshopt_Stream> streams;
        for (const Stream& stream : group.streams)
            streams.push_back({stream.data.data(), stream.layout.elementSize, stream.layout.elementSize});
        const size_t unique = meshopt_generateVertexRemapMulti(remap.data(), identity.data(), identity.size(), group.vertexCount,
                                                               streams.data(), streams.size());
        applyRemap(group, listRefs, remap, unique);
    }

    std::string Cook::secondSetClaim() const{
        const Json& root = doc.json();
        const Json* materials = GltfDocument::arrayOf(root, "materials");
        if (!materials)
            return {};
        std::set<size_t> used;
        for (const Primitive& primitive : primitives){
            size_t material = 0;
            if (GltfDocument::getIndex(root["meshes"][primitive.mesh]["primitives"][primitive.index], "material", material) &&
                    material < materials->size())
                used.insert(material);
        }
        for (size_t m : used){
            const Json& material = (*materials)[m];
            std::string name = material.value("name", std::string());
            if (name.empty())
                name = "material " + std::to_string(m);
            // every texture of the material (core and extension slots): the set it reads after
            // KHR_texture_transform's own texCoord, and its transform
            std::string slotOnSecond;
            std::vector<std::array<double, 5>> firstSetTransforms;
            bool anyTransform = false;
            std::function<void(const Json&, const std::string&)> scan = [&](const Json& node, const std::string& key){
                if (!node.is_object())
                    return;
                if (node.contains("index") && node["index"].is_number()){
                    int set = node.value("texCoord", 0);
                    std::array<double, 5> transform = {0.0, 0.0, 0.0, 1.0, 1.0};   // offset, rotation, scale
                    const Json extensions = node.value("extensions", Json::object());
                    if (extensions.is_object() && extensions.contains("KHR_texture_transform") && extensions["KHR_texture_transform"].is_object()){
                        const Json& t = extensions["KHR_texture_transform"];
                        if (t.contains("texCoord") && t["texCoord"].is_number_integer()) set = t["texCoord"].get<int>();
                        const Json offset = t.value("offset", Json::array({0.0, 0.0}));
                        const Json scale = t.value("scale", Json::array({1.0, 1.0}));
                        if (offset.is_array() && offset.size() == 2 && offset[0].is_number() && offset[1].is_number()){
                            transform[0] = offset[0].get<double>();
                            transform[1] = offset[1].get<double>();
                        }
                        if (t.contains("rotation") && t["rotation"].is_number()) transform[2] = t["rotation"].get<double>();
                        if (scale.is_array() && scale.size() == 2 && scale[0].is_number() && scale[1].is_number()){
                            transform[3] = scale[0].get<double>();
                            transform[4] = scale[1].get<double>();
                        }
                    }
                    const bool identity = transform == std::array<double, 5>{0.0, 0.0, 0.0, 1.0, 1.0};
                    anyTransform = anyTransform || !identity;
                    if (set >= 1 && slotOnSecond.empty())
                        slotOnSecond = key;
                    if (set == 0 && std::find(firstSetTransforms.begin(), firstSetTransforms.end(), transform) == firstSetTransforms.end())
                        firstSetTransforms.push_back(transform);
                    return;
                }
                for (auto it = node.begin(); it != node.end(); ++it)
                    scan(*it, it.key());
            };
            scan(material, "");
            if (!slotOnSecond.empty())
                return "Generate Lightmap UVs would replace the second UV set the material '" + name + "' samples (" + slotOnSecond +
                       "): turn Generate Lightmap UVs off, or give that texture the first UV set and export again";
            // the loader draws a second transform of the first set through the second set when
            // the file has none (GltfNormalize's KHR_texture_transform bake)
            if (anyTransform && firstSetTransforms.size() == 2)
                return "Generate Lightmap UVs would take the second UV set the material '" + name + "' draws its second texture "
                       "transform through: turn Generate Lightmap UVs off, or give the material's textures one transform and export again";
        }
        return {};
    }

    bool Cook::unwrapLightmaps(std::string& error){
        if (!settings.generateLightmapUVs)
            return true;
        const std::string claim = secondSetClaim();
        if (!claim.empty()){
            error = request.assetPath + ": " + claim;
            return false;
        }
        const Json& root = doc.json();
        std::map<size_t, std::vector<size_t>> byMesh;
        for (size_t p = 0; p < primitives.size(); p++)
            byMesh[primitives[p].mesh].push_back(p);
        std::map<size_t, std::string> refused;      // mesh -> why it keeps the file's second set
        std::map<int, std::vector<float>> positions;
        for (size_t p = 0; p < primitives.size(); p++){
            const Primitive& primitive = primitives[p];
            Group& group = groups[(size_t)primitive.group];
            if (group.locked){
                refused.emplace(primitive.mesh, group.lockReason);
                continue;
            }
            if (!positions.count(primitive.group))
                positions[primitive.group] = positionsOf(group);
            if (positions[primitive.group].size() != group.vertexCount * 3)
                refused.emplace(primitive.mesh, "its positions are not three floats");
        }
        // a group's vertices split for every mesh that draws them: one refused mesh refuses the others
        auto spread = [&](){
            for (bool changed = true; changed;){
                changed = false;
                for (const Group& group : groups){
                    bool any = false;
                    for (size_t p : group.primitives) any = any || refused.count(primitives[p].mesh) > 0;
                    if (!any)
                        continue;
                    for (size_t p : group.primitives)
                        changed = refused.emplace(primitives[p].mesh, "its vertices are shared with a mesh that cannot be unwrapped").second || changed;
                }
            }
        };
        spread();
        for (const auto& [mesh, members] : byMesh){
            if (refused.count(mesh))
                continue;
            std::vector<std::vector<uint32_t>> lists(members.size());
            std::vector<LightmapUnwrapPrimitive> inputs(members.size());
            std::string why;
            for (size_t i = 0; i < members.size() && why.empty(); i++){
                const Primitive& primitive = primitives[members[i]];
                const Group& group = groups[(size_t)primitive.group];
                if (primitive.indices){
                    if (!doc.readIndices(*primitive.indices, lists[i], error))
                        return false;
                }else{
                    lists[i].resize(group.vertexCount);
                    for (size_t v = 0; v < group.vertexCount; v++) lists[i][v] = (uint32_t)v;
                }
                if (lists[i].size() % 3 != 0 || std::any_of(lists[i].begin(), lists[i].end(), [&](uint32_t v){ return v >= group.vertexCount; })){
                    why = "its indices are not a triangle list over its vertices";
                    break;
                }
                const std::vector<float>& groupPositions = positions[primitive.group];
                inputs[i] = {groupPositions.data(), group.vertexCount, lists[i].data(), lists[i].size()};
            }
            std::vector<std::vector<float>> corners;
            if (why.empty() && !unwrapLightmapUvs(inputs, corners, why) && why.empty())
                why = "xatlas failed";
            if (!why.empty()){
                refused.emplace(mesh, why);
                continue;
            }
            for (size_t i = 0; i < members.size(); i++){
                const Primitive& primitive = primitives[members[i]];
                PrimitiveLightmap& out = lightmaps[members[i]];
                out.lod0 = std::move(corners[i]);
                if (primitive.authored.empty())
                    continue;
                // a folded level's corner takes the set of the LOD 0 vertex it is, else the
                // nearest one: the level samples the texels LOD 0 was baked into
                const std::vector<float>& at = positions[primitive.group];
                std::vector<int64_t> firstCorner(groups[(size_t)primitive.group].vertexCount, -1);
                for (size_t c = 0; c < lists[i].size(); c++)
                    if (firstCorner[lists[i][c]] < 0) firstCorner[lists[i][c]] = (int64_t)c;
                std::vector<uint32_t> byX;
                for (uint32_t v = 0; v < firstCorner.size(); v++)
                    if (firstCorner[v] >= 0) byX.push_back(v);
                std::sort(byX.begin(), byX.end(), [&](uint32_t a, uint32_t b){ return at[a * 3] < at[b * 3] || (at[a * 3] == at[b * 3] && a < b); });
                auto nearest = [&](uint32_t v) -> uint32_t {
                    const float* q = &at[(size_t)v * 3];
                    size_t start = (size_t)(std::lower_bound(byX.begin(), byX.end(), q[0], [&](uint32_t a, float x){ return at[a * 3] < x; }) - byX.begin());
                    uint32_t best = byX.empty() ? v : byX[std::min(start, byX.size() - 1)];
                    double bestDistance = std::numeric_limits<double>::max();
                    auto consider = [&](uint32_t candidate){
                        const float* c = &at[(size_t)candidate * 3];
                        const double d = (double)(c[0] - q[0]) * (c[0] - q[0]) + (double)(c[1] - q[1]) * (c[1] - q[1]) + (double)(c[2] - q[2]) * (c[2] - q[2]);
                        if (d < bestDistance){ bestDistance = d; best = candidate; }
                        return (double)(c[0] - q[0]) * (c[0] - q[0]);
                    };
                    for (size_t k = start; k < byX.size(); k++) if (consider(byX[k]) > bestDistance) break;
                    for (size_t k = start; k-- > 0;) if (consider(byX[k]) > bestDistance) break;
                    return best;
                };
                for (const std::vector<uint32_t>& level : primitive.authored){
                    std::vector<float> uvs(level.size() * 2, 0.0f);
                    for (size_t c = 0; c < level.size(); c++){
                        const uint32_t v = level[c] < firstCorner.size() && firstCorner[level[c]] >= 0 ? level[c] : nearest(level[c]);
                        if (v >= firstCorner.size() || firstCorner[v] < 0)
                            continue;
                        uvs[c * 2] = out.lod0[(size_t)firstCorner[v] * 2];
                        uvs[c * 2 + 1] = out.lod0[(size_t)firstCorner[v] * 2 + 1];
                    }
                    out.authored.push_back(std::move(uvs));
                }
            }
        }
        // a mesh xatlas refused takes the meshes sharing its vertices with it
        spread();
        for (auto it = lightmaps.begin(); it != lightmaps.end();)
            it = refused.count(primitives[it->first].mesh) ? lightmaps.erase(it) : std::next(it);
        for (const auto& [mesh, why] : refused){
            std::string name;
            if (const Json* meshes = GltfDocument::arrayOf(root, "meshes"); meshes && mesh < meshes->size())
                name = (*meshes)[mesh].value("name", std::string());
            if (name.empty())
                name = "mesh " + std::to_string(mesh);
            record.warnings.push_back(name + " got no generated lightmap UVs (it keeps the file's second UV set, if any): " + why);
        }
        return true;
    }

    void Cook::applyLightmap(Group& group, std::vector<std::vector<uint32_t>>& lists, std::vector<std::vector<uint32_t>*>& listRefs,
                             const std::vector<std::pair<size_t, size_t>>& levelOf){
        for (size_t p : group.primitives)
            if (!lightmaps.count(p))
                return;
        std::vector<float> values;
        for (size_t i = 0; i < group.primitives.size(); i++){
            const std::vector<float>& lod0 = lightmaps[group.primitives[i]].lod0;
            values.insert(values.end(), lod0.begin(), lod0.end());
        }
        for (const auto& [owner, level] : levelOf){
            const std::vector<float>& uvs = lightmaps[group.primitives[owner]].authored[level];
            values.insert(values.end(), uvs.begin(), uvs.end());
        }
        // a morph target moves no lightmap UV: its TEXCOORD_1 offsets go with the set they moved
        Json& root = doc.json();
        for (auto it = group.streams.begin(); it != group.streams.end();){
            if (it->semantic != "TEXCOORD_1" || it->target < 0){
                ++it;
                continue;
            }
            dropped.insert(it->accessor);
            for (size_t p : group.primitives){
                Json& json = root["meshes"][primitives[p].mesh]["primitives"][primitives[p].index];
                if (json.contains("targets") && (size_t)it->target < json["targets"].size()) json["targets"][(size_t)it->target].erase("TEXCOORD_1");
            }
            it = group.streams.erase(it);
        }
        setCornerStream(group, lists, listRefs, "TEXCOORD_1", values, 2);
        for (Stream& stream : group.streams){
            if (stream.semantic != "TEXCOORD_1" || stream.target >= 0)
                continue;
            // already on the 16-bit grid (unwrapLightmapUvs): stored as it is in every family
            const std::vector<float> floats = floatsOf(stream.data, stream.layout);
            stream.data.resize(floats.size() * 2);
            for (size_t i = 0; i < floats.size(); i++){
                const uint16_t stored = (uint16_t)std::lround(std::clamp(floats[i], 0.0f, 1.0f) * 65535.0f);
                std::memcpy(stream.data.data() + i * 2, &stored, 2);
            }
            stream.layout.componentType = gltf::UNSIGNED_SHORT;
            stream.layout.normalized = true;
            stream.layout.elementSize = 4;
            stream.lightmap = true;
            stream.quantized = true;
        }
    }

    void Cook::recordSecondUvLevels(){
        const Json& root = doc.json();
        const Json* meshes = GltfDocument::arrayOf(root, "meshes");
        record.secondUvLevels.assign(meshes ? meshes->size() : 0, 0);
        std::vector<bool> seen(record.secondUvLevels.size(), false);
        for (size_t p = 0; p < primitives.size(); p++){
            const Primitive& primitive = primitives[p];
            if (primitive.mesh >= record.secondUvLevels.size())
                continue;
            uint32_t levels = 0;
            if (lightmaps.count(p)){
                levels = 65535;
            }else{
                for (const auto& [semantic, accessor] : primitive.attributes){
                    GltfAccessorLayout layout;
                    std::string ignored;
                    if (semantic != "TEXCOORD_1" || !doc.accessorLayout(accessor, layout, ignored))
                        continue;
                    levels = layout.componentType == gltf::FLOAT ? ModelCooker::kFloatUvLevels
                           : layout.normalized && layout.componentType == gltf::UNSIGNED_SHORT ? 65535
                           : layout.normalized && layout.componentType == gltf::UNSIGNED_BYTE ? 255 : 0;
                }
            }
            uint32_t& out = record.secondUvLevels[primitive.mesh];
            // a mesh is as coarse as its coarsest primitive, and has no set when one has none
            out = seen[primitive.mesh] ? std::min(out, levels) : levels;
            seen[primitive.mesh] = true;
        }
    }

    // Scale Factor scales the model about its origin, as Unity's does: positions (and their morph
    // deltas), node translations, the inverse binds' translations and translation keys. Rotations
    // and the nodes' own scales stay, so a skin binds as before: each joint's matrix and its
    // inverse bind are the same matrices seen at another size.
    void Cook::scaleNodes(){
        if (settings.scaleFactor == 1.0f)
            return;
        const double factor = settings.scaleFactor;
        Json& root = doc.json();
        if (root.contains("nodes") && root["nodes"].is_array()){
            for (Json& node : root["nodes"]){
                if (node.contains("translation") && node["translation"].is_array())
                    for (Json& value : node["translation"])
                        if (value.is_number()) value = value.get<double>() * factor;
                if (node.contains("matrix") && node["matrix"].is_array() && node["matrix"].size() == 16)
                    for (size_t c = 12; c < 15; c++)
                        if (node["matrix"][c].is_number()) node["matrix"][c] = node["matrix"][c].get<double>() * factor;
            }
        }
        if (const Json* skins = GltfDocument::arrayOf(root, "skins")){
            for (const Json& skin : *skins){
                size_t accessor = 0;
                if (GltfDocument::getIndex(skin, "inverseBindMatrices", accessor))
                    scaledAccessors[accessor] = true;
            }
        }
        if (const Json* animations = GltfDocument::arrayOf(root, "animations")){
            for (const Json& animation : *animations){
                const Json channels = animation.value("channels", Json::array());
                const Json samplers = animation.value("samplers", Json::array());
                for (const Json& channel : channels){
                    size_t sampler = 0, output = 0;
                    if (channel.value("target", Json::object()).value("path", std::string()) == "translation" &&
                            GltfDocument::getIndex(channel, "sampler", sampler) && sampler < samplers.size() &&
                            GltfDocument::getIndex(samplers[sampler], "output", output))
                        scaledAccessors.emplace(output, false);
                }
            }
        }
    }

    void Cook::scaleStream(Stream& stream) const{
        if (settings.scaleFactor == 1.0f)
            return;
        // a quantized source's positions become floats: its integers cannot hold every size
        std::vector<float> values = floatsOf(stream.data, stream.layout);
        for (float& value : values)
            value *= settings.scaleFactor;
        stream.layout.componentType = gltf::FLOAT;
        stream.layout.normalized = false;
        stream.layout.elementSize = (size_t)stream.layout.components * sizeof(float);
        stream.data.resize(values.size() * sizeof(float));
        std::memcpy(stream.data.data(), values.data(), stream.data.size());
    }

    void Cook::scaleOther(size_t accessor, std::vector<uint8_t>& data, const GltfAccessorLayout& layout){
        const auto scaled = scaledAccessors.find(accessor);
        if (scaled == scaledAccessors.end())
            return;
        if (layout.componentType != gltf::FLOAT || layout.normalized){
            if (!scaleSkipNoted){
                scaleSkipNoted = true;
                record.warnings.push_back(request.assetPath + ": Scale Factor left accessor " + std::to_string(accessor) +
                                          " as it is: its values are not floats");
            }
            return;
        }
        const size_t components = (size_t)layout.components;
        for (size_t e = 0; e < layout.count; e++){
            for (size_t c = 0; c < components; c++){
                // a matrix scales its translation (column-major: elements 12-14)
                if (scaled->second && (c < 12 || c > 14))
                    continue;
                float value;
                std::memcpy(&value, data.data() + (e * components + c) * sizeof(float), sizeof(float));
                value *= settings.scaleFactor;
                std::memcpy(data.data() + (e * components + c) * sizeof(float), &value, sizeof(float));
            }
        }
    }

    void Cook::collectSurface(const Group& group, const std::vector<std::vector<uint32_t>>& lists){
        const std::vector<float> positions = positionsOf(group);
        if (positions.empty())
            return;
        std::vector<float> normals;
        for (const Stream& stream : group.streams)
            if (stream.semantic == "NORMAL" && stream.target < 0 && stream.layout.components == 3)
                normals = floatsOf(stream.data, stream.layout);
        for (size_t i = 0; i < group.primitives.size() && i < lists.size(); i++){
            const Primitive& primitive = primitives[group.primitives[i]];
            if (primitive.mode != 4)
                continue;   // strips and fans: what the audit counts is a triangle list's
            SurfaceSoup& soup = surfaces[primitive.mesh];
            soup.hasNormals = soup.hasNormals && !normals.empty();
            for (uint32_t index : lists[i]){
                soup.positions.insert(soup.positions.end(), positions.begin() + (std::ptrdiff_t)index * 3, positions.begin() + (std::ptrdiff_t)index * 3 + 3);
                if (soup.hasNormals)
                    soup.normals.insert(soup.normals.end(), normals.begin() + (std::ptrdiff_t)index * 3, normals.begin() + (std::ptrdiff_t)index * 3 + 3);
            }
            if (!soup.hasNormals)
                soup.normals.clear();
        }
    }

    void Cook::collectLockedSurface(const Group& group){
        std::vector<std::vector<uint32_t>> lists(group.primitives.size());
        for (size_t i = 0; i < group.primitives.size(); i++){
            const Primitive& primitive = primitives[group.primitives[i]];
            std::string ignored;
            if (primitive.indices){
                if (!doc.readIndices(*primitive.indices, lists[i], ignored))
                    lists[i].clear();
            }else{
                for (size_t v = 0; v < group.vertexCount; v++)
                    lists[i].push_back((uint32_t)v);
            }
            // what cannot be read as triangles of these vertices is not measured
            const bool triangles = lists[i].size() % 3 == 0 &&
                                   std::all_of(lists[i].begin(), lists[i].end(), [&](uint32_t index){ return index < group.vertexCount; });
            if (!triangles)
                lists[i].clear();
        }
        // the attributes of different counts that locked it: a position each vertex has, at least
        for (const Stream& stream : group.streams)
            if (stream.semantic == "POSITION" && stream.target < 0 && stream.layout.count != group.vertexCount)
                return;
        for (const Stream& stream : group.streams)
            if (stream.semantic == "NORMAL" && stream.target < 0 && stream.layout.count != group.vertexCount)
                return;
        collectSurface(group, lists);
    }

    void Cook::measureSurfaces(){
        const Json* meshes = GltfDocument::arrayOf(doc.json(), "meshes");
        for (const auto& [mesh, soup] : surfaces){
            std::string name = meshes && mesh < meshes->size() ? (*meshes)[mesh].value("name", std::string()) : std::string();
            if (name.empty())
                name = "mesh " + std::to_string(mesh);
            // authored normals only: Normals Calculate makes them at the Smoothing Angle
            const bool authored = settings.normals == ModelNormals::Import && soup.hasNormals;
            const MeshSurfaceStats stats = ModelCooker::measureSurface(soup.positions, authored ? soup.normals : std::vector<float>(),
                                                                       kFacetedAngle);
            if (stats.openEdges > 0){
                record.openMeshes.push_back(ModelCooker::openSurfaceLine(name, stats));
                if (stats.holed())
                    record.holedMeshes.push_back(record.openMeshes.back());
            }
            if (stats.faceted())
                record.facetedMeshes.push_back(name + ": " + std::to_string(stats.splitSoftEdges) + " of " + std::to_string(stats.softEdges) +
                                               " soft edges drawn hard");
        }
        surfaces.clear();
    }

    bool Cook::processGroup(Group& group, std::string& error){
        std::vector<std::vector<uint32_t>> lists(group.primitives.size());
        for (size_t i = 0; i < group.primitives.size(); i++){
            Primitive& primitive = primitives[group.primitives[i]];
            if (primitive.indices){
                if (!doc.readIndices(*primitive.indices, lists[i], error))
                    return false;
                for (uint32_t index : lists[i]){
                    if (index >= group.vertexCount){
                        error = request.assetPath + " " + meshLabel(doc.json(), primitive.mesh, primitive.index) + " has an index past its vertices";
                        return false;
                    }
                }
            }else{
                lists[i].resize(group.vertexCount);
                for (size_t v = 0; v < group.vertexCount; v++)
                    lists[i][v] = (uint32_t)v;
            }
            if (lists[i].size() % 3 != 0){
                group.locked = true;
                group.lockReason = "its index count is not a multiple of 3";
                return true;
            }
        }
        collectSurface(group, lists);
        // the folded MSFT_lod levels follow every pass with LOD 0, after it (its vertices first)
        std::vector<std::pair<size_t, size_t>> levelOf;     // lists past the primitives': (primitive, level)
        for (size_t i = 0; i < group.primitives.size(); i++){
            Primitive& primitive = primitives[group.primitives[i]];
            for (size_t l = 0; l < primitive.authored.size(); l++){
                lists.push_back(primitive.authored[l]);
                levelOf.push_back({i, l});
            }
        }
        auto ownerOf = [&](size_t list){ return list < group.primitives.size() ? list : levelOf[list - group.primitives.size()].first; };
        const bool reorder = settings.optimizeMesh != OptimizeMesh::Nothing || settings.normals == ModelNormals::Calculate ||
                             settings.tangents == ModelTangents::Calculate;
        std::vector<std::vector<uint32_t>*> listRefs;
        for (std::vector<uint32_t>& list : lists)
            listRefs.push_back(&list);
        // Generate Lightmap UVs first: every pass below sees its seams (S105 R15)
        applyLightmap(group, lists, listRefs, levelOf);
        auto combined = [&](){
            std::vector<uint32_t> all;
            for (const std::vector<uint32_t>& list : lists)
                all.insert(all.end(), list.begin(), list.end());
            return all;
        };
        auto streamsOf = [&](){
            std::vector<meshopt_Stream> streams;
            for (const Stream& stream : group.streams)
                streams.push_back({stream.data.data(), stream.layout.elementSize, stream.layout.elementSize});
            return streams;
        };

        // Normals: Calculate, per corner across the creases (or the FBX's smoothing groups), then
        // indexed again over every stream
        const auto smoothingStream = std::find_if(group.streams.begin(), group.streams.end(),
                                                  [](const Stream& s){ return s.semantic == kSmoothingGroupSemantic && s.target < 0; });
        if (settings.normals == ModelNormals::Calculate){
            const std::vector<float> positions = positionsOf(group);
            if (positions.empty()){
                record.warnings.push_back(meshLabel(doc.json(), primitives[group.primitives[0]].mesh, primitives[group.primitives[0]].index) +
                                          " kept its normals: its positions are not three floats");
            }else{
                const std::vector<uint32_t> all = combined();
                const bool wantsGroups = settings.smoothnessSource != SmoothnessSource::FromAngle;
                const bool useGroups = wantsGroups && smoothingStream != group.streams.end();
                if (wantsGroups && !useGroups && !smoothingGroupsNoted){
                    smoothingGroupsNoted = true;
                    record.warnings.push_back(request.assetPath + " has no smoothing groups (a glTF, or an FBX without them): its normals "
                                              "follow the Smoothing Angle");
                }
                const float crease = settings.smoothingAngle * 3.14159265358979f / 180.0f;
                std::vector<float> normals(all.size() * 3);
                if (useGroups){
                    const std::vector<float> ids = floatsOf(smoothingStream->data, smoothingStream->layout);
                    normals = calculateNormals(all, positions, crease, settings.normalsWeighting.value_or(NormalsWeighting::AreaAndAngle), &ids);
                }else if (settings.normalsWeighting){
                    normals = calculateNormals(all, positions, crease, *settings.normalsWeighting, nullptr);
                }else{
                    // a section without Normals Weighting cooks as earlier versions did
                    meshopt_generateNormals(normals.data(), all.data(), all.size(), positions.data(), group.vertexCount, sizeof(float) * 3,
                                            crease, 0.0f);
                }
                setCornerStream(group, lists, listRefs, "NORMAL", normals, 3);
            }
        }
        dropStreams(group, kSmoothingGroupSemantic);
        // Tangents: Calculate, MikkTSpace over the normals and the first UV set
        if (settings.tangents == ModelTangents::Calculate && settings.normals != ModelNormals::None){
            const std::vector<float> positions = positionsOf(group);
            auto streamOf = [&](const char* semantic) -> const Stream* {
                for (const Stream& stream : group.streams)
                    if (stream.semantic == semantic && stream.target < 0) return &stream;
                return nullptr;
            };
            const Stream* normal = streamOf("NORMAL");
            const Stream* uv = streamOf("TEXCOORD_0");
            const std::string label = meshLabel(doc.json(), primitives[group.primitives[0]].mesh, primitives[group.primitives[0]].index);
            if (positions.empty() || !normal || !uv || normal->layout.components != 3 || uv->layout.components != 2 || !normal->encoded.empty()){
                record.warnings.push_back(label + " got no calculated tangents: they need positions, normals and a first UV set");
            }else{
                const std::vector<float> normals = floatsOf(normal->data, normal->layout);
                const std::vector<float> uvs = floatsOf(uv->data, uv->layout);
                const std::vector<uint32_t> all = combined();
                std::vector<float> tangents(all.size() * 4);
                meshopt_generateTangents(tangents.data(), all.data(), all.size(), positions.data(), group.vertexCount, sizeof(float) * 3,
                                         normals.data(), sizeof(float) * 3, uvs.data(), sizeof(float) * 2, meshopt_TangentCompatible);
                setCornerStream(group, lists, listRefs, "TANGENT", tangents, 4);
            }
        }
        if (isCancelled())
            return true;

        // Everything: exact duplicates welded
        if (settings.optimizeMesh == OptimizeMesh::Everything && settings.weldVertices){
            const std::vector<uint32_t> all = combined();
            std::vector<uint32_t> remap(group.vertexCount);
            const std::vector<meshopt_Stream> streams = streamsOf();
            const size_t before = group.vertexCount;
            const size_t unique = meshopt_generateVertexRemapMulti(remap.data(), all.data(), all.size(), group.vertexCount,
                                                                   streams.data(), streams.size());
            dedupeBefore += (long long)before;
            dedupeRemoved += (long long)before - (long long)unique;
            applyRemap(group, listRefs, remap, unique);
        }

        // Everything, Polygon Order: the vertex cache's and overdraw's triangle order (never on a
        // primitive drawn blended, never one worse for the cache than the source's)
        if (settings.optimizeMesh == OptimizeMesh::Everything || settings.optimizeMesh == OptimizeMesh::PolygonOrder){
            const std::vector<float> positions = positionsOf(group);
            for (size_t i = 0; i < lists.size(); i++){
                Primitive& primitive = primitives[group.primitives[ownerOf(i)]];
                if (primitive.blended){
                    if (i < group.primitives.size())
                        record.keptOrder.push_back(meshLabel(doc.json(), primitive.mesh, primitive.index) + " (blended)");
                    continue;
                }
                std::vector<uint32_t>& list = lists[i];
                if (list.empty())
                    continue;
                std::vector<uint32_t> optimized(list.size());
                meshopt_optimizeVertexCache(optimized.data(), list.data(), list.size(), group.vertexCount);
                if (!positions.empty()){
                    std::vector<uint32_t> overdraw(list.size());
                    meshopt_optimizeOverdraw(overdraw.data(), optimized.data(), optimized.size(), positions.data(), group.vertexCount,
                                             sizeof(float) * 3, 1.05f);
                    optimized.swap(overdraw);
                }
                const float before = meshopt_analyzeVertexCache(list.data(), list.size(), group.vertexCount, 16, 0, 0).acmr;
                const float after = meshopt_analyzeVertexCache(optimized.data(), optimized.size(), group.vertexCount, 16, 0, 0).acmr;
                if (after <= before)
                    list.swap(optimized);
            }
        }
        if (isCancelled())
            return true;

        // Everything, Vertex Order: the fetch order
        if (settings.optimizeMesh == OptimizeMesh::Everything || settings.optimizeMesh == OptimizeMesh::VertexOrder){
            const std::vector<uint32_t> all = combined();
            std::vector<uint32_t> remap(group.vertexCount);
            const size_t unique = meshopt_optimizeVertexFetchRemap(remap.data(), all.data(), all.size(), group.vertexCount);
            applyRemap(group, listRefs, remap, unique);
        }

        for (size_t i = 0; i < levelOf.size(); i++)
            primitives[group.primitives[levelOf[i].first]].authored[levelOf[i].second] = std::move(lists[group.primitives.size() + i]);
        for (size_t i = 0; i < group.primitives.size(); i++){
            Primitive& primitive = primitives[group.primitives[i]];
            if (!primitive.indices && !reorder)
                continue;
            primitive.list = std::move(lists[i]);
            primitive.indexed = true;
            primitive.newIndices = !primitive.indices;
        }
        return true;
    }

    bool Cook::finishIndices(std::string& error){
        for (Group& group : groups){
            // a locked group's lists, as they are (and the processed ones that kept theirs)
            for (size_t p : group.primitives){
                Primitive& primitive = primitives[p];
                if (primitive.indexed || !primitive.indices)
                    continue;
                if (!doc.readIndices(*primitive.indices, primitive.list, error))
                    return false;
                primitive.indexed = true;
            }
            const bool wide = group.vertexCount > 65535;
            for (size_t p : group.primitives){
                Primitive& primitive = primitives[p];
                if (!primitive.indexed)
                    continue;
                if (settings.indexFormat == IndexFormat::Bits16 && wide){
                    error = request.assetPath + " " + meshLabel(doc.json(), primitive.mesh, primitive.index) + " has " +
                            std::to_string(group.vertexCount) + " vertices, more than 16-bit indices reach (65,535): "
                            "set Index Format to Auto or 32 bit";
                    return false;
                }
                primitive.indexType = settings.indexFormat == IndexFormat::Bits32 || wide ? gltf::UNSIGNED_INT : gltf::UNSIGNED_SHORT;
            }
        }
        return true;
    }

    void Cook::quantize(Group& group){
        const ModelCooker::QuantizationBits bits = ModelCooker::quantizationBits(settings.meshCompression);
        if (bits.position == 0)
            return;
        for (Stream& stream : group.streams){
            if (stream.target >= 0 || stream.layout.componentType != gltf::FLOAT || stream.layout.normalized ||
                    (stream.accessor < sourceAccessors && otherUse[stream.accessor]))
                continue;
            const size_t count = stream.layout.count;
            const std::vector<float> values = floatsOf(stream.data, stream.layout);
            const std::string& semantic = stream.semantic;
            if (semantic == "POSITION" && stream.layout.components == 3){
                stream.encoded.resize(count * 12);
                meshopt_encodeFilterExp(stream.encoded.data(), count, 12, bits.position, values.data(), meshopt_EncodeExpSharedComponent);
                std::vector<uint8_t> decoded = stream.encoded;
                meshopt_decodeFilterExp(decoded.data(), count, 12);
                double worst = 0.0;
                for (size_t v = 0; v < count; v++){
                    float d[3];
                    std::memcpy(d, decoded.data() + v * 12, 12);
                    const double dx = d[0] - values[v * 3], dy = d[1] - values[v * 3 + 1], dz = d[2] - values[v * 3 + 2];
                    worst = std::max(worst, std::sqrt(dx * dx + dy * dy + dz * dz));
                }
                record.positionError = std::max(record.positionError, worst);
                stream.data = decoded;
                stream.filter = "EXPONENTIAL";
                stream.quantized = true;
            }else if ((semantic == "NORMAL" && stream.layout.components == 3) || (semantic == "TANGENT" && stream.layout.components == 4)){
                const size_t stride = bits.normal <= 8 ? 4 : 8;
                std::vector<float> input(count * 4);
                for (size_t v = 0; v < count; v++){
                    const size_t c = (size_t)stream.layout.components;
                    float x = values[v * c], y = values[v * c + 1], z = values[v * c + 2];
                    const float length = std::sqrt(x * x + y * y + z * z);
                    if (length > 0.0f){ x /= length; y /= length; z /= length; }
                    input[v * 4] = x;
                    input[v * 4 + 1] = y;
                    input[v * 4 + 2] = z;
                    input[v * 4 + 3] = c == 4 ? (values[v * c + 3] < 0.0f ? -1.0f : 1.0f) : 0.0f;
                }
                stream.encoded.resize(count * stride);
                meshopt_encodeFilterOct(stream.encoded.data(), count, stride, bits.normal, input.data());
                stream.data = stream.encoded;
                GltfDocument::decodeOctahedral(stream.data.data(), count, stride);
                stream.layout.componentType = stride == 4 ? gltf::BYTE : gltf::SHORT;
                stream.layout.normalized = true;
                // the filter's elements are four components; a normal reads the first three
                stream.layout.elementSize = stride;
                stream.filter = "OCTAHEDRAL";
                stream.quantized = true;
            }else if (semantic.rfind("TEXCOORD_", 0) == 0 && stream.layout.components == 2){
                const bool unit = std::all_of(values.begin(), values.end(), [](float v){ return v >= 0.0f && v <= 1.0f; });
                if (unit){
                    // N bits of precision in 16-bit normalized integers (core glTF)
                    const double levels = (double)((1 << bits.uv) - 1);
                    stream.data.resize(count * 4);
                    for (size_t i = 0; i < count * 2; i++){
                        const double q = std::round(values[i] * levels);
                        const uint16_t stored = (uint16_t)std::lround(q / levels * 65535.0);
                        std::memcpy(stream.data.data() + i * 2, &stored, 2);
                    }
                    stream.layout.componentType = gltf::UNSIGNED_SHORT;
                    stream.layout.normalized = true;
                    stream.layout.elementSize = 4;
                }else{
                    stream.encoded.resize(count * 8);
                    meshopt_encodeFilterExp(stream.encoded.data(), count, 8, bits.uv, values.data(), meshopt_EncodeExpSharedComponent);
                    stream.data = stream.encoded;
                    meshopt_decodeFilterExp(stream.data.data(), count, 8);
                    stream.filter = "EXPONENTIAL";
                }
                stream.quantized = true;
            }else if (semantic.rfind("COLOR_", 0) == 0 && (stream.layout.components == 3 || stream.layout.components == 4)){
                const size_t c = (size_t)stream.layout.components;
                stream.data.resize(count * c);
                for (size_t i = 0; i < count * c; i++)
                    stream.data[i] = (uint8_t)std::lround(std::clamp(values[i], 0.0f, 1.0f) * 255.0f);
                stream.layout.componentType = gltf::UNSIGNED_BYTE;
                stream.layout.normalized = true;
                stream.layout.elementSize = c;
                stream.quantized = true;
            }
        }
    }

    // The index codec may turn a triangle's corners (its winding kept), and the runtime builds
    // levels from what it decodes: the cook takes the lists through one round trip of the group's
    // index view, as assemble lays it out, before it bakes (a second trip changes nothing)
    void Cook::settleIndexRotation(Group& group){
        if (settings.meshCompression == MeshCompression::Off)
            return;
        std::vector<uint32_t> all;
        std::map<size_t, size_t> offsets;
        std::vector<std::pair<size_t, size_t>> slices;
        for (size_t p : group.primitives){
            const Primitive& primitive = primitives[p];
            if (!primitive.indexed)
                continue;
            // a painted primitive keeps its corners where they are (assemble encodes it as a sequence)
            if (primitive.mode != 4 || primitive.list.size() % 3 != 0 || primitive.painted)
                return;
            const size_t key = primitive.indices && !primitive.newIndices ? *primitive.indices : std::numeric_limits<size_t>::max() - p;
            auto [at, added] = offsets.emplace(key, all.size());
            if (added)
                all.insert(all.end(), primitive.list.begin(), primitive.list.end());
            slices.emplace_back(p, at->second);
        }
        if (all.empty())
            return;
        const size_t vertexBound = *std::max_element(all.begin(), all.end()) + 1;
        std::vector<unsigned char> encoded(meshopt_encodeIndexBufferBound(all.size(), vertexBound));
        encoded.resize(meshopt_encodeIndexBuffer(encoded.data(), encoded.size(), all.data(), all.size()));
        std::vector<uint32_t> decoded(all.size());
        if (encoded.empty() || meshopt_decodeIndexBuffer(decoded.data(), decoded.size(), sizeof(uint32_t), encoded.data(), encoded.size()) != 0)
            return;
        for (const auto& [p, offset] : slices){
            std::vector<uint32_t>& list = primitives[p].list;
            std::copy(decoded.begin() + (std::ptrdiff_t)offset, decoded.begin() + (std::ptrdiff_t)(offset + list.size()), list.begin());
        }
    }

    // MSFT_lod (R4): each lower level's primitive whose attributes are the base primitive's (the
    // same semantics and formats, no morph targets) has its vertices appended to the base's and
    // becomes one of its levels; the others give the generated levels' triangle targets. The
    // lower levels' own meshes stay in the file (the loader takes them off the scene).
    bool Cook::foldAuthoredLods(const std::vector<GltfLodChain>& chains, std::string& error){
        if (settings.generateLods == GenerateLods::Off || chains.empty())
            return true;
        Json& root = doc.json();
        if (!GltfDocument::arrayOf(root, "meshes") || !GltfDocument::arrayOf(root, "accessors"))
            return true;
        doc.prepareViews();
        const Json* meshes = GltfDocument::arrayOf(root, "meshes");
        std::set<size_t> foldedMeshes;
        for (const GltfLodChain& chain : chains){
            const size_t base = (size_t)chain.base.mesh;
            if (chain.base.mesh < 0 || base >= meshes->size() || !foldedMeshes.insert(base).second)
                continue;
            const Json& baseMesh = (*meshes)[base];
            if (!baseMesh.contains("primitives") || !baseMesh["primitives"].is_array())
                continue;
            for (size_t p = 0; p < baseMesh["primitives"].size(); p++){
                const Json& primitive = root["meshes"][base]["primitives"][p];
                auto triangles = [&](const Json& object, std::vector<uint32_t>& list, size_t& vertices) -> bool {
                    size_t position = 0;
                    if ((int)object.value("mode", 4) != 4 || !object.contains("attributes") ||
                            !GltfDocument::getIndex(object["attributes"], "POSITION", position))
                        return false;
                    GltfAccessorLayout layout;
                    std::string ignored;
                    if (!doc.accessorLayout(position, layout, ignored))
                        return false;
                    vertices = layout.count;
                    size_t indices = 0;
                    if (GltfDocument::getIndex(object, "indices", indices)){
                        if (!doc.readIndices(indices, list, ignored))
                            return false;
                    }else{
                        list.resize(vertices);
                        for (size_t v = 0; v < vertices; v++)
                            list[v] = (uint32_t)v;
                    }
                    return list.size() % 3 == 0 && std::all_of(list.begin(), list.end(), [&](uint32_t i){ return i < vertices; });
                };
                std::vector<uint32_t> baseList;
                size_t baseVertices = 0;
                if (!triangles(primitive, baseList, baseVertices) || primitive.contains("targets"))
                    continue;
                // the levels that match fold; the rest give targets
                std::vector<std::pair<size_t, float>> matching;     // level mesh, its coverage
                std::vector<long long> targets;
                for (const GltfLodLevel& level : chain.levels){
                    if (level.mesh < 0 || (size_t)level.mesh >= meshes->size())
                        continue;
                    const Json& levelMesh = (*meshes)[(size_t)level.mesh];
                    if (!levelMesh.contains("primitives") || !levelMesh["primitives"].is_array() || p >= levelMesh["primitives"].size())
                        continue;
                    const Json& other = levelMesh["primitives"][p];
                    std::vector<uint32_t> list;
                    size_t vertices = 0;
                    if (!triangles(other, list, vertices))
                        continue;
                    bool same = !other.contains("targets") && other["attributes"].size() == primitive["attributes"].size();
                    for (auto it = primitive["attributes"].begin(); same && it != primitive["attributes"].end(); ++it){
                        size_t mine = 0, theirs = 0;
                        GltfAccessorLayout a, b;
                        std::string ignored;
                        same = it->is_number_unsigned() && GltfDocument::getIndex(other["attributes"], it.key().c_str(), theirs) &&
                               GltfDocument::getIndex(primitive["attributes"], it.key().c_str(), mine) &&
                               doc.accessorLayout(mine, a, ignored) && doc.accessorLayout(theirs, b, ignored) &&
                               a.componentType == b.componentType && a.components == b.components && a.normalized == b.normalized;
                    }
                    if (same)
                        matching.push_back({(size_t)level.mesh, level.screenCoverage});
                    else
                        targets.push_back((long long)list.size() / 3);
                }
                // float positions only: the folded accessor's bounds are recomputed from them
                GltfAccessorLayout position;
                std::string ignored;
                if (!doc.accessorLayout(primitive["attributes"]["POSITION"].get<size_t>(), position, ignored) ||
                        position.componentType != gltf::FLOAT){
                    for (const auto& level : matching){
                        const Json& other = root["meshes"][level.first]["primitives"][p];
                        std::vector<uint32_t> list;
                        size_t count = 0;
                        triangles(other, list, count);
                        targets.push_back((long long)list.size() / 3);
                    }
                    matching.clear();
                }
                if (!targets.empty())
                    targetLevels[{base, p}] = targets;
                if (matching.empty())
                    continue;
                // the base's streams with every matching level's vertices after its own
                std::vector<std::pair<std::vector<uint32_t>, float>> levels;
                std::map<std::string, std::vector<uint8_t>> streams;
                std::map<std::string, GltfAccessorLayout> layouts;
                for (auto it = primitive["attributes"].begin(); it != primitive["attributes"].end(); ++it){
                    if (!doc.readAccessorRaw(it->get<size_t>(), streams[it.key()], layouts[it.key()], error))
                        return false;
                }
                size_t vertices = baseVertices;
                for (const auto& [levelMesh, coverage] : matching){
                    const Json& other = root["meshes"][levelMesh]["primitives"][p];
                    std::vector<uint32_t> list;
                    size_t count = 0;
                    triangles(other, list, count);
                    for (auto it = other["attributes"].begin(); it != other["attributes"].end(); ++it){
                        std::vector<uint8_t> data;
                        GltfAccessorLayout layout;
                        if (!doc.readAccessorRaw(it->get<size_t>(), data, layout, error))
                            return false;
                        if (layout.count != count){
                            error = request.assetPath + " " + meshLabel(root, levelMesh, p) + ": an MSFT_lod level's attributes have different counts";
                            return false;
                        }
                        streams[it.key()].insert(streams[it.key()].end(), data.begin(), data.end());
                    }
                    for (uint32_t& index : list)
                        index += (uint32_t)vertices;
                    vertices += count;
                    levels.push_back({std::move(list), coverage});
                }
                // the base primitive's accessors now hold every level's vertices
                for (auto it = primitive["attributes"].begin(); it != primitive["attributes"].end(); ++it){
                    const size_t accessor = it->get<size_t>();
                    const GltfAccessorLayout& layout = layouts[it.key()];
                    const size_t stride = (layout.elementSize + 3) / 4 * 4;
                    std::vector<uint8_t> bytes(vertices * stride, 0);
                    for (size_t v = 0; v < vertices; v++)
                        std::memcpy(bytes.data() + v * stride, streams[it.key()].data() + v * layout.elementSize, layout.elementSize);
                    const size_t view = doc.addView(std::move(bytes), stride, gltf::ARRAY_BUFFER);
                    Json& json = root["accessors"][accessor];
                    json["bufferView"] = view;
                    json.erase("byteOffset");
                    json.erase("sparse");
                    json["count"] = vertices;
                    if (it.key() == "POSITION" && layout.componentType == gltf::FLOAT && layout.components == 3){
                        const std::vector<uint8_t>& data = streams[it.key()];
                        float lo[3], hi[3];
                        for (int c = 0; c < 3; c++){ lo[c] = std::numeric_limits<float>::max(); hi[c] = -std::numeric_limits<float>::max(); }
                        for (size_t v = 0; v < vertices; v++){
                            float value[3];
                            std::memcpy(value, data.data() + v * 12, 12);
                            for (int c = 0; c < 3; c++){ lo[c] = std::min(lo[c], value[c]); hi[c] = std::max(hi[c], value[c]); }
                        }
                        json["min"] = Json::array({lo[0], lo[1], lo[2]});
                        json["max"] = Json::array({hi[0], hi[1], hi[2]});
                    }
                }
                foldedLevels[{base, p}] = std::move(levels);
                for (const auto& [levelMesh, coverage] : matching){
                    foldedFrom[{base, p}].push_back(levelMesh);
                    foldedPrimitives.insert({levelMesh, p});
                }
            }
        }
        doc.pruneViews();
        return true;
    }

    void Cook::buildLods(Group& group){
        if (settings.generateLods == GenerateLods::Off)
            return;
        MeshLodRecipe recipe = MeshLodRecipe::runtime();
        if (settings.generateLods == GenerateLods::On){
            const MeshLodReduction reduction = settings.lodReduction == LodReduction::PreserveDetail ? MeshLodReduction::PRESERVE_DETAIL
                                               : settings.lodReduction == LodReduction::Smallest ? MeshLodReduction::SMALLEST
                                                                                                 : MeshLodReduction::BALANCED;
            recipe = MeshLodRecipe::forReduction(reduction, (unsigned int)settings.lodCount);
        }
        // the levels the runtime would build from this data (RenderSystem::readLodSource): FLOAT
        // positions, and as floats the normal, first uv set and bone weights it decodes
        std::vector<float> positions;
        const Stream* normal = nullptr;
        const Stream* uv = nullptr;
        const Stream* weights = nullptr;
        for (const Stream& stream : group.streams){
            if (stream.target >= 0)
                continue;
            if (stream.semantic == "POSITION" && stream.layout.components == 3 && stream.layout.componentType == gltf::FLOAT && !stream.layout.normalized)
                positions = positionsOf(group);
            if (stream.semantic == "NORMAL" && stream.layout.components == 3)
                normal = &stream;
            if (stream.semantic == "TEXCOORD_0" && stream.layout.components == 2)
                uv = &stream;
            if (stream.semantic == "WEIGHTS_0" && stream.layout.components == 4)
                weights = &stream;
        }
        if (positions.empty())
            return;
        // element by element: a filtered normal's elements are wider than its components
        auto guide = [&](const Stream* stream){
            std::vector<float> out;
            if (!stream || stream->layout.count != group.vertexCount)
                return out;
            const size_t components = (size_t)stream->layout.components;
            const size_t size = (size_t)gltf::componentSize(stream->layout.componentType);
            out.resize(group.vertexCount * components);
            for (size_t v = 0; v < group.vertexCount; v++)
                for (size_t c = 0; c < components; c++)
                    out[v * components + c] = componentValue(stream->data.data() + v * stream->layout.elementSize + c * size,
                                                             stream->layout.componentType, stream->layout.normalized);
            return out;
        };
        const std::vector<float> normals = guide(normal), uvs = guide(uv), skinWeights = guide(weights);
        for (size_t p : group.primitives){
            Primitive& primitive = primitives[p];
            if (!primitive.indexed || primitive.mode != 4 || primitive.list.size() % 3 != 0)
                continue;
            if (!primitive.authored.empty()){
                // MSFT_lod's levels as the file has them; `error` measured, as the generated ones'
                for (size_t l = 0; l < primitive.authored.size() && l + 1 < (size_t)MAX_MESH_LODS; l++){
                    const double deviation = MeshLodPool::measureDeviation(positions, primitive.list, primitive.authored[l]);
                    primitive.lodDeviation.push_back(deviation);
                    primitive.lods.push_back({primitive.authored[l], (float)deviation});
                    primitive.lodCoverage.push_back(l < primitive.authoredCoverage.size() ? primitive.authoredCoverage[l] : -1.0f);
                }
                record.authoredLodPrimitives++;
                continue;
            }
            MeshLodRecipe levelRecipe = recipe;
            if (!primitive.lodTargets.empty() && primitive.list.size() >= 3){
                // as many levels as MSFT_lod's, reaching its coarsest triangle count
                const double tris = (double)(primitive.list.size() / 3);
                const double last = std::max(1.0, (double)primitive.lodTargets.back());
                levelRecipe.levels = (unsigned int)std::clamp((int)primitive.lodTargets.size(), 1, MAX_MESH_LODS - 1);
                levelRecipe.ratio = (float)std::clamp(std::pow(last / tris, 1.0 / levelRecipe.levels), 0.05, 0.95);
                levelRecipe.targetError = 1.0f;     // the count decides, not an error budget
            }
            MeshLodSource source;
            source.positions = positions;
            source.indices = primitive.list;
            source.indexType = primitive.indexType == gltf::UNSIGNED_INT ? AttributeDataType::UNSIGNED_INT : AttributeDataType::UNSIGNED_SHORT;
            source.normals = normals;
            source.uvs = uvs;
            source.skinWeights = skinWeights;
            const std::shared_ptr<MeshLodData> data = MeshLodPool::buildLevels(source, levelRecipe);
            if (!data || data->numLevels < 2)
                continue;
            const size_t indexSize = primitive.indexType == gltf::UNSIGNED_INT ? 4 : 2;
            for (unsigned int l = 1; l < data->numLevels; l++){
                const MeshLodLevel& level = data->levels[l];
                std::vector<uint32_t> list(level.indexCount);
                for (unsigned int i = 0; i < level.indexCount; i++){
                    const size_t at = ((size_t)level.indexBase + i) * indexSize;
                    if (indexSize == 4){
                        std::memcpy(&list[i], data->indices.data() + at, 4);
                    }else{
                        uint16_t value;
                        std::memcpy(&value, data->indices.data() + at, 2);
                        list[i] = value;
                    }
                }
                primitive.lodDeviation.push_back((double)level.error);
                primitive.lods.push_back({std::move(list), level.error});
                primitive.lodCoverage.push_back(-1.0f);
            }
        }
    }

    size_t Cook::addAccessor(Json accessor){
        Json& root = doc.json();
        if (!root.contains("accessors") || !root["accessors"].is_array())
            root["accessors"] = Json::array();
        root["accessors"].push_back(std::move(accessor));
        return root["accessors"].size() - 1;
    }

    ModelGeometryStats Cook::sourceStats(std::string& error){
        ModelGeometryStats stats;
        std::set<size_t> vertexAccessors, indexAccessors, positionAccessors;
        double transformed = 0.0, shaded = 0.0, covered = 0.0;
        for (const Primitive& primitive : primitives){
            for (const auto& [semantic, accessor] : primitive.attributes){
                vertexAccessors.insert(accessor);
                if (semantic == "POSITION") positionAccessors.insert(accessor);
            }
            for (const auto& target : primitive.targets)
                for (const auto& stream : target)
                    vertexAccessors.insert(stream.second);
            if (primitive.indices) indexAccessors.insert(*primitive.indices);
            std::vector<uint32_t> list;
            size_t vertexCount = 0;
            GltfAccessorLayout layout;
            for (const auto& [semantic, accessor] : primitive.attributes)
                if (semantic == "POSITION" && doc.accessorLayout(accessor, layout, error))
                    vertexCount = layout.count;
            if (primitive.indices){
                if (!doc.readIndices(*primitive.indices, list, error))
                    return stats;
            }else{
                list.resize(vertexCount);
                for (size_t v = 0; v < vertexCount; v++) list[v] = (uint32_t)v;
            }
            if (primitive.mode != 4 || list.size() < 3)
                continue;
            list.resize(list.size() / 3 * 3);
            stats.triangles += (long long)list.size() / 3;
            if (std::any_of(list.begin(), list.end(), [&](uint32_t i){ return i >= vertexCount; }))
                continue;
            transformed += meshopt_analyzeVertexCache(list.data(), list.size(), vertexCount, 16, 0, 0).vertices_transformed;
            for (const auto& [semantic, accessor] : primitive.attributes){
                if (semantic != "POSITION")
                    continue;
                std::vector<float> positions;
                int components = 0;
                if (doc.readAccessorFloats(accessor, positions, components, error) && components == 3){
                    const meshopt_OverdrawStatistics o = meshopt_analyzeOverdraw(list.data(), list.size(), positions.data(), vertexCount, 12);
                    shaded += o.pixels_shaded;
                    covered += o.pixels_covered;
                }
                error.clear();
            }
        }
        for (size_t accessor : positionAccessors){
            GltfAccessorLayout layout;
            if (doc.accessorLayout(accessor, layout, error))
                stats.vertices += (long long)layout.count;
        }
        for (size_t accessor : vertexAccessors){
            GltfAccessorLayout layout;
            if (doc.accessorLayout(accessor, layout, error))
                stats.vertexBytes += align4(layout.elementSize) * layout.count;
        }
        for (size_t accessor : indexAccessors){
            GltfAccessorLayout layout;
            // byte indices are widened to 16 bits at load
            if (doc.accessorLayout(accessor, layout, error))
                stats.indexBytes += std::max<size_t>(layout.elementSize, 2) * layout.count;
        }
        error.clear();
        stats.acmr = stats.triangles > 0 ? transformed / (double)stats.triangles : 0.0;
        stats.overdraw = covered > 0.0 ? shaded / covered : 0.0;
        return stats;
    }

    ModelGeometryStats Cook::outputStats(const std::vector<View>& views){
        ModelGeometryStats stats;
        double transformed = 0.0, shaded = 0.0, covered = 0.0;
        for (const Group& group : groups){
            const std::vector<float> positions = positionsOf(group);
            stats.vertices += (long long)group.vertexCount;
            for (size_t p : group.primitives){
                const Primitive& primitive = primitives[p];
                std::vector<uint32_t> list = primitive.list;
                if (!primitive.indexed){
                    list.resize(group.vertexCount);
                    for (size_t v = 0; v < group.vertexCount; v++) list[v] = (uint32_t)v;
                }
                if (primitive.mode != 4 || list.size() < 3)
                    continue;
                list.resize(list.size() / 3 * 3);
                stats.triangles += (long long)list.size() / 3;
                transformed += meshopt_analyzeVertexCache(list.data(), list.size(), group.vertexCount, 16, 0, 0).vertices_transformed;
                if (!positions.empty()){
                    const meshopt_OverdrawStatistics o = meshopt_analyzeOverdraw(list.data(), list.size(), positions.data(), group.vertexCount, 12);
                    shaded += o.pixels_shaded;
                    covered += o.pixels_covered;
                }
            }
        }
        for (const View& view : views){
            if (view.kind == View::Vertex) stats.vertexBytes += view.data.size();
            if (view.kind == View::Index || view.kind == View::Lod) stats.indexBytes += view.data.size();
        }
        stats.acmr = stats.triangles > 0 ? transformed / (double)stats.triangles : 0.0;
        stats.overdraw = covered > 0.0 ? shaded / covered : 0.0;
        return stats;
    }

    bool Cook::assemble(std::vector<uint8_t>& bin, std::vector<View>& views, std::string& error){
        Json& root = doc.json();
        const bool compress = settings.meshCompression != MeshCompression::Off;
        const int level = settings.meshCompression == MeshCompression::High ? 3 : 2;
        const size_t accessorCount = root.contains("accessors") ? root["accessors"].size() : 0;
        std::vector<bool> placed(accessorCount, false);
        // what each accessor holds now: its layout and data (the groups' streams, the index
        // lists, or the source's bytes)
        std::vector<GltfAccessorLayout> layouts(accessorCount);
        std::vector<std::vector<uint8_t>> data(accessorCount);
        std::vector<std::string> filters(accessorCount, "NONE");
        std::vector<std::vector<uint8_t>> encoded(accessorCount);
        std::vector<bool> fromCook(accessorCount, false);
        std::vector<bool> quantized(accessorCount, false);

        // the index lists' accessors (made for an unindexed primitive, or the source's)
        for (Primitive& primitive : primitives){
            if (!primitive.indexed)
                continue;
            if (primitive.newIndices){
                primitive.indexAccessor = addAccessor(Json{{"componentType", primitive.indexType}, {"count", primitive.list.size()}, {"type", "SCALAR"}});
                root["meshes"][primitive.mesh]["primitives"][primitive.index]["indices"] = primitive.indexAccessor;
            }else{
                primitive.indexAccessor = *primitive.indices;
            }
        }
        // the calculated normals and tangents, and the lightmap UVs, of primitives that had none
        for (Group& group : groups){
            for (Stream& stream : group.streams){
                if (!stream.newAccessor)
                    continue;
                stream.accessor = addAccessor(Json{{"componentType", stream.layout.componentType}, {"count", stream.layout.count},
                                                   {"type", gltf::typeName(stream.layout.components)}});
                stream.newAccessor = false;
                for (size_t p : group.primitives)
                    root["meshes"][primitives[p].mesh]["primitives"][primitives[p].index]["attributes"][stream.semantic] = stream.accessor;
            }
        }
        // the source accessors of folded MSFT_lod levels nothing else reads: no bytes (an accessor
        // without a bufferView is valid glTF, and they keep their indices)
        std::vector<bool> foldedAway(accessorCount, false);
        for (size_t a : dropped)
            if (a < accessorCount) foldedAway[a] = true;
        if (!foldedPrimitives.empty()){
            auto dropIfUnused = [&](size_t a){
                if (a < sourceAccessors && !otherUse[a] && !indexUse[a] && vertexGroups[a].empty())
                    foldedAway[a] = true;
            };
            for (const auto& [mesh, p] : foldedPrimitives){
                const Json& primitive = root["meshes"][mesh]["primitives"][p];
                for (auto it = primitive["attributes"].begin(); it != primitive["attributes"].end(); ++it)
                    dropIfUnused(it->get<size_t>());
                size_t indices = 0;
                if (GltfDocument::getIndex(primitive, "indices", indices))
                    dropIfUnused(indices);
            }
        }
        // the levels' accessors
        for (Primitive& primitive : primitives){
            Json& json = root["meshes"][primitive.mesh]["primitives"][primitive.index];
            if (json.contains("extensions") && json["extensions"].contains("JE_mesh_lods") && !primitive.lods.empty())
                json["extensions"].erase("JE_mesh_lods");
            if (primitive.lods.empty())
                continue;
            Json levels = Json::array();
            for (size_t l = 0; l < primitive.lods.size(); l++){
                const auto& [list, lodError] = primitive.lods[l];
                const size_t accessor = addAccessor(Json{{"componentType", primitive.indexType}, {"count", list.size()}, {"type", "SCALAR"}});
                Json level = {{"indices", accessor}, {"error", lodError}};
                // an authored level's switch point (MSFT_screencoverage), optional in contract C1
                if (l < primitive.lodCoverage.size() && primitive.lodCoverage[l] >= 0.0f)
                    level["coverage"] = primitive.lodCoverage[l];
                levels.push_back(std::move(level));
            }
            if (!json.contains("extensions") || !json["extensions"].is_object())
                json["extensions"] = Json::object();
            json["extensions"]["JE_mesh_lods"] = Json{{"recipe", kMeshLodRecipe}, {"levels", levels}};
            // MSFT_lod's own primitives show the same bytes
            const auto folded = foldedFrom.find({primitive.mesh, primitive.index});
            if (folded != foldedFrom.end()){
                for (size_t l = 0; l < folded->second.size() && l < levels.size(); l++){
                    Json& lower = root["meshes"][folded->second[l]]["primitives"][primitive.index];
                    lower["attributes"] = json["attributes"];
                    lower["indices"] = levels[l]["indices"];
                }
            }
        }
        const size_t total = root.contains("accessors") ? root["accessors"].size() : 0;
        layouts.resize(total);
        data.resize(total);
        filters.resize(total, "NONE");
        encoded.resize(total);
        fromCook.resize(total, false);
        quantized.resize(total, false);
        placed.resize(total, false);

        auto indexBytes = [](const std::vector<uint32_t>& list, int type){
            std::vector<uint8_t> out(list.size() * (type == gltf::UNSIGNED_INT ? 4 : 2));
            for (size_t i = 0; i < list.size(); i++){
                if (type == gltf::UNSIGNED_INT){
                    std::memcpy(out.data() + i * 4, &list[i], 4);
                }else{
                    const uint16_t value = (uint16_t)list[i];
                    std::memcpy(out.data() + i * 2, &value, 2);
                }
            }
            return out;
        };
        auto indexLayout = [](size_t count, int type){
            GltfAccessorLayout layout;
            layout.componentType = type;
            layout.components = 1;
            layout.count = count;
            layout.elementSize = type == gltf::UNSIGNED_INT ? 4 : 2;
            return layout;
        };
        for (const Group& group : groups){
            for (const Stream& stream : group.streams){
                layouts[stream.accessor] = stream.layout;
                data[stream.accessor] = stream.data;
                filters[stream.accessor] = stream.filter;
                encoded[stream.accessor] = stream.encoded;
                fromCook[stream.accessor] = true;
                quantized[stream.accessor] = stream.quantized;
            }
        }
        for (const Primitive& primitive : primitives){
            if (!primitive.indexed)
                continue;
            layouts[primitive.indexAccessor] = indexLayout(primitive.list.size(), primitive.indexType);
            data[primitive.indexAccessor] = indexBytes(primitive.list, primitive.indexType);
            fromCook[primitive.indexAccessor] = true;
            const Json& levels = root["meshes"][primitive.mesh]["primitives"][primitive.index].value("extensions", Json::object())
                                     .value("JE_mesh_lods", Json::object()).value("levels", Json::array());
            for (size_t l = 0; l < primitive.lods.size() && l < levels.size(); l++){
                const size_t accessor = levels[l]["indices"].get<size_t>();
                layouts[accessor] = indexLayout(primitive.lods[l].first.size(), primitive.indexType);
                data[accessor] = indexBytes(primitive.lods[l].first, primitive.indexType);
                fromCook[accessor] = true;
            }
        }
        for (size_t a = 0; a < total; a++){
            if (fromCook[a] || (a < foldedAway.size() && foldedAway[a]))
                continue;
            if (!doc.readAccessorRaw(a, data[a], layouts[a], error))
                return false;
            scaleOther(a, data[a], layouts[a]);
        }

        // the views: a group's streams one each (interleaved when a mesh would need more
        // buffers than a player holds and the source did not), its index lists together, its
        // levels together; everything else one per accessor
        std::map<size_t, size_t> sourceViewsOfMesh;
        {
            std::map<size_t, std::set<size_t>> views;
            for (const Primitive& primitive : primitives){
                std::vector<size_t> accessors;
                for (const auto& attribute : primitive.attributes) accessors.push_back(attribute.second);
                for (const auto& target : primitive.targets) for (const auto& stream : target) accessors.push_back(stream.second);
                if (primitive.indices) accessors.push_back(*primitive.indices);
                for (size_t a : accessors){
                    size_t view = 0;
                    if (a < sourceAccessors && GltfDocument::getIndex(root["accessors"][a], "bufferView", view))
                        views[primitive.mesh].insert(view);
                }
            }
            for (const auto& [mesh, set] : views) sourceViewsOfMesh[mesh] = set.size();
        }
        std::map<size_t, size_t> outputViewsOfMesh;
        for (const Group& group : groups){
            const size_t mesh = primitives[group.primitives[0]].mesh;
            outputViewsOfMesh[mesh] += group.streams.size() + 1;
        }
        auto placeVertex = [&](View& view, size_t accessor){
            const size_t offset = view.stride;
            view.accessors.push_back(accessor);
            view.offsets.push_back(offset);
            view.stride += align4(layouts[accessor].elementSize);
            placed[accessor] = true;
        };
        auto fillVertex = [&](View& view){
            view.count = layouts[view.accessors[0]].count;
            view.data.assign(view.count * view.stride, 0);
            const bool filtered = view.filter != "NONE";
            if (filtered)
                view.codecInput.assign(view.count * view.stride, 0);
            for (size_t i = 0; i < view.accessors.size(); i++){
                const size_t a = view.accessors[i];
                const size_t es = layouts[a].elementSize;
                for (size_t e = 0; e < view.count; e++){
                    std::memcpy(view.data.data() + e * view.stride + view.offsets[i], data[a].data() + e * es, es);
                    if (filtered)
                        std::memcpy(view.codecInput.data() + e * view.stride + view.offsets[i], encoded[a].data() + e * es, es);
                }
            }
        };
        for (const Group& group : groups){
            const size_t mesh = primitives[group.primitives[0]].mesh;
            const bool interleave = outputViewsOfMesh[mesh] > std::max(kPlayerMeshBuffers, sourceViewsOfMesh[mesh]);
            View shared;
            shared.kind = View::Vertex;
            shared.target = gltf::ARRAY_BUFFER;
            shared.mesh = mesh;
            for (const Stream& stream : group.streams){
                if (placed[stream.accessor])
                    continue;
                if (interleave && filters[stream.accessor] == "NONE"){
                    placeVertex(shared, stream.accessor);
                    continue;
                }
                View view;
                view.kind = View::Vertex;
                view.target = gltf::ARRAY_BUFFER;
                view.filter = filters[stream.accessor];
                view.mesh = mesh;
                placeVertex(view, stream.accessor);
                fillVertex(view);
                views.push_back(std::move(view));
            }
            if (!shared.accessors.empty()){
                fillVertex(shared);
                views.push_back(std::move(shared));
            }
            View indices, lods;
            indices.kind = View::Index;
            indices.target = gltf::ELEMENT_ARRAY_BUFFER;
            indices.mesh = mesh;
            lods.kind = View::Lod;
            lods.mesh = mesh;
            for (size_t p : group.primitives){
                const Primitive& primitive = primitives[p];
                if (!primitive.indexed)
                    continue;
                if (!placed[primitive.indexAccessor]){
                    indices.accessors.push_back(primitive.indexAccessor);
                    indices.offsets.push_back(indices.data.size());
                    indices.data.insert(indices.data.end(), data[primitive.indexAccessor].begin(), data[primitive.indexAccessor].end());
                    indices.count += layouts[primitive.indexAccessor].count;
                    // a painted primitive's corners are its vertex colors' (V1 R3): the sequence codec, which keeps
                    // every triangle's corner order, where the triangle codec would rotate them
                    indices.triangles = indices.triangles && primitive.mode == 4 && primitive.list.size() % 3 == 0 && !primitive.painted;
                    indices.stride = layouts[primitive.indexAccessor].elementSize;
                    placed[primitive.indexAccessor] = true;
                }
                const Json& levels = root["meshes"][primitive.mesh]["primitives"][primitive.index].value("extensions", Json::object())
                                         .value("JE_mesh_lods", Json::object()).value("levels", Json::array());
                for (size_t l = 0; l < primitive.lods.size() && l < levels.size(); l++){
                    const size_t accessor = levels[l]["indices"].get<size_t>();
                    lods.accessors.push_back(accessor);
                    lods.offsets.push_back(lods.data.size());
                    lods.data.insert(lods.data.end(), data[accessor].begin(), data[accessor].end());
                    lods.count += layouts[accessor].count;
                    lods.stride = layouts[accessor].elementSize;
                    placed[accessor] = true;
                }
            }
            if (!indices.accessors.empty())
                views.push_back(std::move(indices));
            if (!lods.accessors.empty())
                views.push_back(std::move(lods));
        }
        // everything else: one view per accessor, the target it had
        for (size_t a = 0; a < total; a++){
            if (a < foldedAway.size() && foldedAway[a]){
                Json& accessor = root["accessors"][a];
                accessor.erase("bufferView");
                accessor.erase("byteOffset");
                accessor.erase("sparse");
                placed[a] = true;
                continue;
            }
            if (placed[a])
                continue;
            View view;
            view.kind = View::Other;
            view.accessors = {a};
            view.offsets = {0};
            view.stride = layouts[a].elementSize;
            view.count = layouts[a].count;
            view.data = data[a];
            size_t source = 0;
            if (a < sourceAccessors && GltfDocument::getIndex(root["accessors"][a], "bufferView", source)){
                const Json& sourceView = root["bufferViews"][source];
                view.target = (int)sourceView.value("target", 0);
            }
            if (view.target == gltf::ARRAY_BUFFER){
                // a vertex attribute's elements start at multiples of 4
                view.kind = View::Vertex;
                view.stride = align4(layouts[a].elementSize);
                view.data.assign(view.count * view.stride, 0);
                for (size_t e = 0; e < view.count; e++)
                    std::memcpy(view.data.data() + e * view.stride, data[a].data() + e * layouts[a].elementSize, layouts[a].elementSize);
            }else if (view.target == gltf::ELEMENT_ARRAY_BUFFER){
                view.kind = View::Index;
                view.triangles = false;
            }
            placed[a] = true;
            views.push_back(std::move(view));
        }
        // images in bufferViews
        std::vector<std::pair<size_t, size_t>> imageViews;     // image, its view
        if (const Json* images = GltfDocument::arrayOf(root, "images")){
            for (size_t i = 0; i < images->size(); i++){
                size_t source = 0;
                if (!GltfDocument::getIndex((*images)[i], "bufferView", source))
                    continue;
                const uint8_t* bytes = nullptr;
                size_t size = 0, stride = 0;
                if (!doc.viewData(source, bytes, size, stride, error))
                    return false;
                View view;
                view.kind = View::Image;
                view.data.assign(bytes, bytes + size);
                imageViews.push_back({i, views.size()});
                views.push_back(std::move(view));
            }
        }

        // the bytes: the BIN chunk holds raw views and compressed streams; a compressed view's
        // decoded bytes have their place in the fallback buffer (no data, as the extension wants)
        Json bufferViews = Json::array();
        size_t fallbackSize = 0;
        bool anyCompressed = false;
        for (View& view : views){
            Json json = Json::object();
            const bool vertexLike = view.kind == View::Vertex || view.kind == View::Other;
            std::string mode;
            if (compress && view.kind != View::Image && !view.data.empty()){
                if (vertexLike && view.stride % 4 == 0 && view.stride > 0 && view.stride <= 256)
                    mode = "ATTRIBUTES";
                else if ((view.kind == View::Index || view.kind == View::Lod) && (view.stride == 2 || view.stride == 4))
                    mode = view.triangles && view.count % 3 == 0 ? "TRIANGLES" : "INDICES";
            }
            while (bin.size() % 4 != 0)
                bin.push_back(0);
            const size_t binOffset = bin.size();
            if (!mode.empty()){
                std::vector<uint8_t> out;
                if (mode == "ATTRIBUTES"){
                    const std::vector<uint8_t>& input = view.codecInput.empty() ? view.data : view.codecInput;
                    out.resize(meshopt_encodeVertexBufferBound(view.count, view.stride));
                    out.resize(meshopt_encodeVertexBufferLevel(out.data(), out.size(), input.data(), view.count, view.stride, level, kVertexCodecVersion));
                }else{
                    std::vector<uint32_t> values(view.count);
                    for (size_t i = 0; i < view.count; i++){
                        if (view.stride == 4){
                            std::memcpy(&values[i], view.data.data() + i * 4, 4);
                        }else{
                            uint16_t value;
                            std::memcpy(&value, view.data.data() + i * 2, 2);
                            values[i] = value;
                        }
                    }
                    const size_t vertexBound = values.empty() ? 0 : *std::max_element(values.begin(), values.end()) + 1;
                    if (mode == "TRIANGLES"){
                        out.resize(meshopt_encodeIndexBufferBound(view.count, vertexBound));
                        out.resize(meshopt_encodeIndexBuffer(out.data(), out.size(), values.data(), view.count));
                    }else{
                        out.resize(meshopt_encodeIndexSequenceBound(view.count, vertexBound));
                        out.resize(meshopt_encodeIndexSequence(out.data(), out.size(), values.data(), view.count));
                    }
                }
                if (out.empty()){
                    error = "the meshopt encoder failed on a stream of " + request.assetPath;
                    return false;
                }
                bin.insert(bin.end(), out.begin(), out.end());
                fallbackSize = align4(fallbackSize);
                json["buffer"] = 1;
                json["byteOffset"] = fallbackSize;
                json["byteLength"] = view.data.size();
                fallbackSize += view.data.size();
                Json extension = {{"buffer", 0}, {"byteOffset", binOffset}, {"byteLength", out.size()}, {"byteStride", view.stride},
                                  {"count", view.count}, {"mode", mode}};
                if (view.filter != "NONE")
                    extension["filter"] = view.filter;
                json["extensions"] = Json{{"KHR_meshopt_compression", extension}};
                anyCompressed = true;
            }else{
                bin.insert(bin.end(), view.data.begin(), view.data.end());
                json["buffer"] = 0;
                if (binOffset) json["byteOffset"] = binOffset;
                json["byteLength"] = view.data.size();
            }
            if (json.contains("byteOffset") && json["byteOffset"].get<size_t>() == 0)
                json.erase("byteOffset");
            if (view.kind == View::Vertex)
                json["byteStride"] = view.stride;
            if (view.target)
                json["target"] = view.target;
            // (key order: the codec's extension last)
            if (json.contains("extensions")){
                Json extensions = json["extensions"];
                json.erase("extensions");
                json["extensions"] = extensions;
            }
            if (view.data.empty()){
                // glTF wants every bufferView at least one byte long
                json["byteLength"] = 1;
                if (!json.contains("extensions"))
                    bin.push_back(0);
            }
            bufferViews.push_back(json);
        }

        // the accessors point at their views
        for (size_t v = 0; v < views.size(); v++){
            const View& view = views[v];
            for (size_t i = 0; i < view.accessors.size(); i++){
                const size_t a = view.accessors[i];
                Json& accessor = root["accessors"][a];
                const GltfAccessorLayout& layout = layouts[a];
                accessor.erase("sparse");
                accessor["bufferView"] = v;
                if (view.offsets[i]) accessor["byteOffset"] = view.offsets[i];
                else accessor.erase("byteOffset");
                accessor["componentType"] = layout.componentType;
                accessor["count"] = layout.count;
                if (layout.normalized) accessor["normalized"] = true;
                else accessor.erase("normalized");
                if (!accessor.contains("type"))
                    accessor["type"] = gltf::typeName(layout.components);
                // bounds: POSITION's are required and exact; the others are kept where the
                // values only moved, recomputed for floats and dropped for what a level quantized
                bool isPosition = false;
                for (const Primitive& primitive : primitives)
                    for (const auto& attribute : primitive.attributes)
                        isPosition = isPosition || (attribute.first == "POSITION" && attribute.second == a);
                if (layout.componentType == gltf::FLOAT && (isPosition || accessor.contains("min") || accessor.contains("max"))){
                    const std::vector<float> values = floatsOf(data[a], layout);
                    Json mins = Json::array(), maxs = Json::array();
                    for (int c = 0; c < layout.components; c++){
                        float lo = std::numeric_limits<float>::max(), hi = -std::numeric_limits<float>::max();
                        for (size_t e = 0; e < layout.count; e++){
                            lo = std::min(lo, values[e * (size_t)layout.components + (size_t)c]);
                            hi = std::max(hi, values[e * (size_t)layout.components + (size_t)c]);
                        }
                        mins.push_back(lo);
                        maxs.push_back(hi);
                    }
                    accessor["min"] = mins;
                    accessor["max"] = maxs;
                }else if (quantized[a] || (view.kind == View::Index && fromCook[a])){
                    accessor.erase("min");
                    accessor.erase("max");
                }
            }
        }
        for (const auto& [image, view] : imageViews)
            root["images"][image]["bufferView"] = view;
        root["bufferViews"] = bufferViews;
        Json buffers = Json::array();
        buffers.push_back(Json{{"byteLength", bin.size()}});
        if (anyCompressed)
            buffers.push_back(Json{{"byteLength", std::max<size_t>(fallbackSize, 1)},
                                   {"extensions", {{"KHR_meshopt_compression", {{"fallback", true}}}}}});
        root["buffers"] = buffers;
        if (bin.empty()){
            root.erase("buffers");
            root.erase("bufferViews");
        }

        for (const char* name : MESHOPT_NAMES){
            removeExtension(root, "extensionsUsed", name);
            removeExtension(root, "extensionsRequired", name);
        }
        if (anyCompressed){
            addExtension(root, "extensionsUsed", "KHR_meshopt_compression");
            addExtension(root, "extensionsRequired", "KHR_meshopt_compression");
        }
        bool nonCoreTypes = false;
        for (const Group& group : groups)
            for (const Stream& stream : group.streams)
                nonCoreTypes = nonCoreTypes || (stream.quantized && (stream.semantic == "NORMAL" || stream.semantic == "TANGENT"));
        if (nonCoreTypes){
            addExtension(root, "extensionsUsed", "KHR_mesh_quantization");
            addExtension(root, "extensionsRequired", "KHR_mesh_quantization");
        }
        bool anyLods = false;
        for (const Primitive& primitive : primitives)
            anyLods = anyLods || !primitive.lods.empty();
        if (anyLods)
            addExtension(root, "extensionsUsed", "JE_mesh_lods");
        return true;
    }

    bool Cook::run(std::vector<uint8_t>& glb, std::string& error){
        const auto start = std::chrono::steady_clock::now();
        std::vector<uint8_t> sourceBytes;
        if (!doc.load(request.source, error, &sourceBytes))
            return false;
        record.sourceBytes = sourceBytes.size();
        record.sourceExtensions = doc.requiredExtensions();
        record.compression = meshCompressionName(settings.meshCompression);
        record.family = modelFamilyName(request.family);
        // the source as the loader reads it: its findings (R5), the editor-only decodes (R6) and
        // the MSFT_lod chains (R4)
        ModelSourceLoad load;
        if (!ModelSourceDecode::inspect(request.source, request.assetPath, load, error))
            return false;
        record.diagnostics = load.result.diagnostics;
        // a game would load it wrong: the cook fails, and with it the export (R5). The editor keeps
        // loading the source, so the model can still be looked at.
        const std::string blocking = ModelSourceDecode::blockingError(record.diagnostics);
        if (!blocking.empty()){
            error = blocking;
            return false;
        }
        const bool draco = std::find(load.result.handledExtensions.begin(), load.result.handledExtensions.end(),
                                     "KHR_draco_mesh_compression") != load.result.handledExtensions.end();
        if (!ModelSourceDecode::takeDraco(doc, load, error))
            return false;
        if (draco)
            record.transcoded.push_back("KHR_draco_mesh_compression");
        if (!ModelSourceDecode::transcodeImages(doc, request.family != ModelFamily::Web, record.transcoded, error))
            return false;
        if (!foldAuthoredLods(load.result.lodChains, error))
            return false;
        load = ModelSourceLoad();
        Json& root = doc.json();
        const std::string signature = structureSignature(root);
        if (const Json* meshes = GltfDocument::arrayOf(root, "meshes"))
            record.meshes = (int)meshes->size();

        const std::string foreign = foreignViewReference(root, "");
        if (!foreign.empty()){
            if (!record.transcoded.empty()){
                error = request.assetPath + " cannot ship as it is (" + foreign.substr(1) + " refers to a bufferView from an extension "
                        "the cook does not know), and it needs " + record.transcoded.front() + " decoded: export it again without one of them";
                return false;
            }
            // a file the cook cannot rewrite safely ships as it is
            std::ifstream in(request.source, std::ios::binary);
            glb.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            record.passThrough = true;
            record.diskBytes = glb.size();
            record.requiredExtensions = record.sourceExtensions;
            record.warnings.push_back("Shipped as it is: " + foreign.substr(1) + " refers to a bufferView from an extension the cook does not know");
            if (settings.generateLightmapUVs)
                record.warnings.push_back("Generate Lightmap UVs did nothing: the file ships as it is");
            if (settings.scaleFactor != 1.0f)
                record.warnings.push_back("Scale Factor is not applied: the file ships as it is");
            return true;
        }

        if (!collect(error))
            return false;
        scaleNodes();
        record.primitives = (int)primitives.size();
        buildGroups();
        record.before = sourceStats(error);
        if (!error.empty())
            return false;
        for (Group& group : groups){
            if (!readGroup(group, error))
                return false;
            dropUnwanted(group);
        }
        // each mesh's lightmap UVs from its source triangles, the same in every family (S105 R17)
        if (!unwrapLightmaps(error))
            return false;
        recordSecondUvLevels();
        for (Group& group : groups){
            if (!group.locked && !processGroup(group, error))
                return false;
            if (group.locked)
                collectLockedSurface(group);
            // the smoothing groups were for Normals Calculate: never shipped
            dropStreams(group, kSmoothingGroupSemantic);
            if (isCancelled()){
                error = "cancelled";
                return false;
            }
            if (group.locked){
                const Primitive& first = primitives[group.primitives[0]];
                record.warnings.push_back(meshLabel(root, first.mesh, first.index) + " kept its vertex order: " + group.lockReason);
            }
        }
        measureSurfaces();
        if (!finishIndices(error))
            return false;
        // the model's size (the reference of every deviation)
        float lo[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        float hi[3] = {-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
        for (const Group& group : groups){
            const std::vector<float> positions = positionsOf(group);
            for (size_t i = 0; i + 2 < positions.size(); i += 3)
                for (int c = 0; c < 3; c++){
                    lo[c] = std::min(lo[c], positions[i + (size_t)c]);
                    hi[c] = std::max(hi[c], positions[i + (size_t)c]);
                }
        }
        if (lo[0] <= hi[0])
            record.modelSize = std::sqrt((double)(hi[0] - lo[0]) * (hi[0] - lo[0]) + (double)(hi[1] - lo[1]) * (hi[1] - lo[1]) +
                                         (double)(hi[2] - lo[2]) * (hi[2] - lo[2]));
        for (Group& group : groups){
            quantize(group);
            settleIndexRotation(group);
            buildLods(group);
            if (isCancelled()){
                error = "cancelled";
                return false;
            }
        }
        std::vector<uint8_t> bin;
        std::vector<View> views;
        if (!assemble(bin, views, error))
            return false;
        if (structureSignature(root) != signature){
            error = "the cook would change " + request.assetPath + "'s nodes, meshes, materials or animations: it is not written";
            return false;
        }
        glb = GltfDocument::writeGlb(root, bin);
        record.after = outputStats(views);
        record.diskBytes = glb.size();
        record.requiredExtensions = doc.requiredExtensions();
        record.duplicatePercent = dedupeBefore > 0 ? (double)dedupeRemoved * 100.0 / (double)dedupeBefore : 0.0;
        // the levels over every primitive that has them
        long long lod0 = 0;
        for (const Primitive& primitive : primitives){
            if (primitive.lods.empty())
                continue;
            record.lodPrimitives++;
            lod0 += (long long)primitive.list.size() / 3;
            for (size_t l = 0; l < primitive.lods.size(); l++){
                if (record.lods.size() <= l){
                    ModelLodLevelStats level;
                    level.level = (int)l + 1;
                    record.lods.push_back(level);
                }
                ModelLodLevelStats& level = record.lods[l];
                level.triangles += (long long)primitive.lods[l].first.size() / 3;
                level.error = std::max(level.error, (double)primitive.lods[l].second);
                if (record.modelSize > 0.0)
                    level.deviation = std::max(level.deviation, primitive.lodDeviation[l] / record.modelSize);
            }
        }
        for (ModelLodLevelStats& level : record.lods)
            level.share = lod0 > 0 ? (double)level.triangles / (double)lod0 : 0.0;
        record.cookMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return true;
    }

}

bool ModelCooker::isCookableModel(const std::string& path){
    std::string extension = fs::path(path).extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    return extension == ".gltf" || extension == ".glb" || extension == ".fbx";
}

MeshSurfaceStats ModelCooker::measureSurface(const std::vector<float>& positions, const std::vector<float>& normals, float smoothingAngle){
    MeshSurfaceStats stats;
    const size_t corners = positions.size() / 3;
    const size_t triangles = corners / 3;
    // the corners welded by position, bit for bit (a file's split corners repeat it exactly; -0
    // is 0)
    struct PositionHash {
        size_t operator()(const std::array<uint32_t, 3>& bits) const {
            return (size_t)bits[0] * 73856093u ^ (size_t)bits[1] * 19349663u ^ (size_t)bits[2] * 83492791u;
        }
    };
    std::unordered_map<std::array<uint32_t, 3>, uint32_t, PositionHash> welded;
    welded.reserve(corners);
    std::vector<uint32_t> ids(corners);
    // a corner of each welded position
    std::vector<size_t> cornerOf;
    cornerOf.reserve(corners);
    for (size_t c = 0; c < corners; c++){
        std::array<uint32_t, 3> bits;
        for (int k = 0; k < 3; k++){
            const float value = positions[c * 3 + (size_t)k] + 0.0f;
            std::memcpy(&bits[(size_t)k], &value, sizeof(float));
        }
        const auto [it, added] = welded.emplace(bits, (uint32_t)welded.size());
        if (added)
            cornerOf.push_back(c);
        ids[c] = it->second;
    }
    for (size_t c = 0; c < triangles * 3; c++)
        for (int k = 0; k < 3; k++){
            const float value = positions[c * 3 + (size_t)k];
            stats.min[k] = c == 0 ? value : std::min(stats.min[k], value);
            stats.max[k] = c == 0 ? value : std::max(stats.max[k], value);
        }
    // `from` is the end the first triangle leaves the edge by: an open edge's direction
    struct Use { uint32_t count = 0, from = 0; size_t first = 0, second = 0; };
    std::unordered_map<uint64_t, Use> edges;
    edges.reserve(corners);
    for (size_t t = 0; t < triangles; t++){
        const float* p = positions.data() + t * 9;
        const double u[3] = {(double)p[3] - p[0], (double)p[4] - p[1], (double)p[5] - p[2]};
        const double v[3] = {(double)p[6] - p[0], (double)p[7] - p[1], (double)p[8] - p[2]};
        const double cross[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        stats.surfaceArea += (float)(0.5 * std::sqrt(cross[0] * cross[0] + cross[1] * cross[1] + cross[2] * cross[2]));
        for (int k = 0; k < 3; k++){
            const uint32_t a = ids[t * 3 + (size_t)k], b = ids[t * 3 + (size_t)(k + 1) % 3];
            if (a == b)
                continue;   // a degenerate triangle's
            Use& use = edges[(uint64_t)std::min(a, b) << 32 | std::max(a, b)];
            if (use.count == 0){
                use.first = t;
                use.from = a;
            }else if (use.count == 1){
                use.second = t;
            }
            use.count++;
        }
    }
    auto faceNormal = [&](size_t t, float out[3]){
        const float* p = positions.data() + t * 9;
        const float u[3] = {p[3] - p[0], p[4] - p[1], p[5] - p[2]}, v[3] = {p[6] - p[0], p[7] - p[1], p[8] - p[2]};
        out[0] = u[1] * v[2] - u[2] * v[1];
        out[1] = u[2] * v[0] - u[0] * v[2];
        out[2] = u[0] * v[1] - u[1] * v[0];
        const float length = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
        if (length <= 0.0f)
            return false;
        for (int c = 0; c < 3; c++) out[c] /= length;
        return true;
    };
    // the normal triangle t gives the corner welded as `id`
    auto cornerNormal = [&](size_t t, uint32_t id) -> const float* {
        for (size_t k = 0; k < 3; k++)
            if (ids[t * 3 + k] == id) return normals.data() + (t * 3 + k) * 3;
        return nullptr;
    };
    const bool withNormals = normals.size() == positions.size();
    const float softest = std::cos(1.0f * 3.14159265358979f / 180.0f);
    const float hardest = std::cos(std::min(smoothingAngle, 180.0f) * 3.14159265358979f / 180.0f);
    for (const auto& [edge, use] : edges){
        const uint32_t ends[2] = {(uint32_t)(edge >> 32), (uint32_t)(edge & 0xffffffffu)};
        stats.edges++;
        if (use.count == 1){
            stats.openEdges++;
            continue;
        }
        if (use.count != 2 || !withNormals)
            continue;
        float a[3], b[3];
        if (!faceNormal(use.first, a) || !faceNormal(use.second, b))
            continue;
        const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        if (dot >= softest || dot < hardest)
            continue;
        stats.softEdges++;
        bool split = true;
        for (uint32_t id : ends){
            const float* n0 = cornerNormal(use.first, id);
            const float* n1 = cornerNormal(use.second, id);
            if (n0 && n1 && n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2] >= 0.999f * std::sqrt((n0[0] * n0[0] + n0[1] * n0[1] + n0[2] * n0[2]) *
                                                                                                 (n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2])))
                split = false;
        }
        if (split)
            stats.splitSoftEdges++;
    }
    if (stats.openEdges == 0)
        return stats;
    // the open edges that share an end are one loop (union-find over their ends)
    std::unordered_map<uint32_t, uint32_t> parent;
    auto root = [&](uint32_t id){
        uint32_t top = id;
        for (auto it = parent.emplace(top, top).first; it->second != top; it = parent.find(top))
            top = it->second;
        while (id != top){
            uint32_t& up = parent[id];
            id = std::exchange(up, top);
        }
        return top;
    };
    for (const auto& [edge, use] : edges)
        if (use.count == 1){
            const uint32_t a = root((uint32_t)(edge >> 32)), b = root((uint32_t)(edge & 0xffffffffu));
            if (a != b)
                parent[a] = b;
        }
    // each loop's vector area, from the bounds' centre (a closed loop's does not depend on it;
    // a near one keeps the floats exact)
    const double centre[3] = {((double)stats.min[0] + stats.max[0]) * 0.5, ((double)stats.min[1] + stats.max[1]) * 0.5,
                              ((double)stats.min[2] + stats.max[2]) * 0.5};
    struct Span { MeshSurfaceStats::OpenLoop loop; double vector[3] = {0.0, 0.0, 0.0}; };
    std::unordered_map<uint32_t, size_t> slot;
    std::vector<Span> spans;
    for (const auto& [edge, use] : edges){
        if (use.count != 1)
            continue;
        const uint32_t from = use.from, to = from == (uint32_t)(edge >> 32) ? (uint32_t)(edge & 0xffffffffu) : (uint32_t)(edge >> 32);
        const auto [it, added] = slot.emplace(root(from), spans.size());
        if (added)
            spans.emplace_back();
        Span& span = spans[it->second];
        const float* a = positions.data() + cornerOf[from] * 3;
        const float* b = positions.data() + cornerOf[to] * 3;
        if (span.loop.edges++ == 0)
            for (int k = 0; k < 3; k++)
                span.loop.min[k] = span.loop.max[k] = a[k];
        for (const float* point : {a, b})
            for (int k = 0; k < 3; k++){
                span.loop.min[k] = std::min(span.loop.min[k], point[k]);
                span.loop.max[k] = std::max(span.loop.max[k], point[k]);
            }
        const double p[3] = {a[0] - centre[0], a[1] - centre[1], a[2] - centre[2]};
        const double q[3] = {b[0] - centre[0], b[1] - centre[1], b[2] - centre[2]};
        span.vector[0] += 0.5 * (p[1] * q[2] - p[2] * q[1]);
        span.vector[1] += 0.5 * (p[2] * q[0] - p[0] * q[2]);
        span.vector[2] += 0.5 * (p[0] * q[1] - p[1] * q[0]);
    }
    for (Span& span : spans){
        span.loop.area = (float)std::sqrt(span.vector[0] * span.vector[0] + span.vector[1] * span.vector[1] + span.vector[2] * span.vector[2]);
        stats.loops.push_back(span.loop);
    }
    // the largest loops first, the order of a hash map aside
    std::sort(stats.loops.begin(), stats.loops.end(), [](const MeshSurfaceStats::OpenLoop& a, const MeshSurfaceStats::OpenLoop& b){
        if (a.edges != b.edges) return a.edges > b.edges;
        for (int k = 0; k < 3; k++)
            if (a.min[k] != b.min[k]) return a.min[k] < b.min[k];
        return a.area > b.area;
    });
    return stats;
}

bool MeshSurfaceStats::isBase(const OpenLoop& loop) const{
    const float near = (max[1] - min[1]) * kBaseHeightShare;
    return max[1] > min[1] && loop.max[1] - loop.min[1] <= near && loop.max[1] <= min[1] + near;
}

bool MeshSurfaceStats::holed() const{
    if (openEdges == 0 || surfaceArea <= 0.0f)
        return false;
    float span = 0.0f;
    bool other = false;
    for (const OpenLoop& loop : loops){
        span += loop.area;
        other = other || !isBase(loop);
    }
    return other && span < kHoleSpanShare * surfaceArea;
}

std::string ModelCooker::openSurfaceLine(const std::string& name, const MeshSurfaceStats& stats){
    std::string line = name + ": " + std::to_string(stats.openEdges) + " open edge" + (stats.openEdges == 1 ? "" : "s") + " in " +
                       std::to_string(stats.loops.size()) + " loop" + (stats.loops.size() == 1 ? "" : "s");
    float size = 0.0f;
    for (int k = 0; k < 3; k++)
        size = std::max(size, stats.max[k] - stats.min[k]);
    // within this of a side of the bounds, a loop is "at" it (a cap's rim, bit for bit or near)
    const float near = size * 0.01f;
    auto number = [](float value){
        char text[32];
        std::snprintf(text, sizeof(text), "%.3g", (double)value);
        return std::string(text);
    };
    static const char* const axes[3] = {"x", "y", "z"};
    static const char* const lowest[3] = {"its -X side", "its bottom", "its -Z side"};
    static const char* const highest[3] = {"its +X side", "its top", "its +Z side"};
    for (size_t i = 0; i < stats.loops.size() && i < 3; i++){
        const MeshSurfaceStats::OpenLoop& loop = stats.loops[i];
        std::string where;
        for (int k = 0; k < 3 && where.empty(); k++){
            // (a flat mesh's loop lies in its plane: no side of it is "at")
            if (loop.max[k] - loop.min[k] > near || stats.max[k] - stats.min[k] <= near)
                continue;
            if (loop.max[k] >= stats.max[k] - near) where = std::string("at ") + highest[k] + " (" + axes[k] + " " + number(loop.max[k]) + ")";
            else if (loop.min[k] <= stats.min[k] + near) where = std::string("at ") + lowest[k] + " (" + axes[k] + " " + number(loop.min[k]) + ")";
        }
        if (where.empty()){
            where = "around";
            for (int k = 0; k < 3; k++)
                where += std::string(k ? ", " : " ") + axes[k] + " " + number(loop.min[k]) + ".." + number(loop.max[k]);
        }
        line += (i ? "; " : ", ") + where;
    }
    if (stats.loops.size() > 3)
        line += "; and " + std::to_string(stats.loops.size() - 3) + " more";
    return line;
}

ModelCooker::QuantizationBits ModelCooker::quantizationBits(MeshCompression compression){
    switch (compression){
        case MeshCompression::Low: return {16, 14, 10, 8};
        case MeshCompression::Medium: return {14, 12, 8, 8};
        case MeshCompression::High: return {12, 10, 8, 8};
        default: return {};
    }
}

uint32_t ModelCooker::secondUvLevels(uint32_t sourceLevels, MeshCompression compression){
    // the lossy levels quantize float sets only (quantize: TEXCOORD_n of FLOAT); a generated set is 16 bits
    const int bits = quantizationBits(compression).uv;
    if (sourceLevels == kFloatUvLevels && bits > 0)
        return (1u << bits) - 1u;
    return sourceLevels;
}

uint32_t ModelCooker::coarsestSecondUvLevels(const ModelCookRecord& record, int mesh, const ModelImportSettings& settings,
                                             const ModelProjectSettings& project){
    if (mesh < 0 || (size_t)mesh >= record.secondUvLevels.size())
        return 0;
    uint32_t coarsest = std::numeric_limits<uint32_t>::max();
    for (size_t f = 0; f < kModelFamilyCount; f++)
        coarsest = std::min(coarsest, secondUvLevels(record.secondUvLevels[(size_t)mesh], settings.resolve((ModelFamily)f, project).meshCompression));
    return coarsest;
}

bool ModelCooker::sourceFiles(const fs::path& source, std::vector<fs::path>& extra, std::string& error){
    extra.clear();
    std::ifstream in(source, std::ios::binary);
    if (!in){
        error = "cannot read " + source.filename().generic_string();
        return false;
    }
    std::vector<uint8_t> head(12);
    in.read(reinterpret_cast<char*>(head.data()), 12);
    std::string text;
    if (in.gcount() == 12 && std::memcmp(head.data(), "glTF", 4) == 0){
        uint32_t chunkLength = 0;
        in.read(reinterpret_cast<char*>(&chunkLength), 4);
        in.seekg(4, std::ios::cur);
        if (!in || chunkLength > (64u << 20)){
            error = source.filename().generic_string() + " has an invalid JSON chunk";
            return false;
        }
        text.resize(chunkLength);
        in.read(text.data(), chunkLength);
    }else{
        in.clear();
        in.seekg(0);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const GltfDocument::Json json = GltfDocument::Json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object()){
        error = source.filename().generic_string() + " is not valid glTF JSON";
        return false;
    }
    if (const GltfDocument::Json* buffers = GltfDocument::arrayOf(json, "buffers")){
        for (const GltfDocument::Json& buffer : *buffers){
            const std::string uri = buffer.value("uri", std::string());
            if (uri.empty() || uri.rfind("data:", 0) == 0)
                continue;
            std::string decoded;
            for (size_t i = 0; i < uri.size(); i++){
                auto hex = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
                if (uri[i] == '%' && i + 2 < uri.size() && hex(uri[i + 1]) >= 0 && hex(uri[i + 2]) >= 0){
                    decoded.push_back((char)(hex(uri[i + 1]) * 16 + hex(uri[i + 2])));
                    i += 2;
                }else{
                    decoded.push_back(uri[i]);
                }
            }
            extra.push_back(source.parent_path() / FileUtils::pathFromUtf8(decoded));
        }
    }
    return true;
}

bool ModelCooker::planKey(ModelCookCache& cache, const ModelCookRequest& request, std::string& key, std::string& error){
    std::vector<fs::path> extra;
    if (!sourceFiles(request.source, extra, error))
        return false;
    std::string sha;
    if (!cache.sourceHash(request.source, extra, sha)){
        error = "cannot read " + request.assetPath + " or one of its buffers";
        return false;
    }
    key = ModelCookCache::key(sha, request.settings, request.family, request.blended, request.painted);
    return true;
}

bool ModelCooker::cookToMemory(const ModelCookRequest& request, std::vector<uint8_t>& glb, ModelCookRecord& record, std::string& error,
                               const std::function<bool()>& cancelled){
    record = ModelCookRecord();
    Cook cook(request, record, cancelled);
    return cook.run(glb, error);
}

ModelCookResult ModelCooker::cook(ModelCookCache& cache, const ModelCookRequest& request, const std::function<bool()>& cancelled){
    ModelCookResult result;
    if (!planKey(cache, request, result.key, result.error))
        return result;
    if (cache.has(result.key) && cache.load(result.key, result.record)){
        result.ok = true;
        result.cacheHit = true;
        return result;
    }
    std::vector<uint8_t> glb;
    if (!cookToMemory(request, glb, result.record, result.error, cancelled)){
        result.cancelled = result.error == "cancelled";
        return result;
    }
    result.record.key = result.key;
    if (!cache.store(result.key, glb, result.record, result.error))
        return result;
    result.ok = true;
    return result;
}
