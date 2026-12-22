// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ModelHeader.h"

#include "htmlui/compat/Hash.h"
#include "model/GltfDocument.h"
#include "model/ModelCookCache.h"
#include "model/ModelCooker.h"

#include "tiny_obj_loader.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

bool editor::readModelHeader(const fs::path& file, ModelHeader& out, std::string& error){
    out = ModelHeader();
    std::ifstream in(file, std::ios::binary);
    if (!in){
        error = "cannot read " + file.filename().generic_string();
        return false;
    }
    char head[12] = {};
    in.read(head, 12);
    std::string text;
    if (in.gcount() == 12 && std::memcmp(head, "glTF", 4) == 0){
        uint32_t length = 0, type = 0;
        in.read(reinterpret_cast<char*>(&length), 4);
        in.read(reinterpret_cast<char*>(&type), 4);
        if (!in || type != 0x4E4F534A || length > (256u << 20)){
            error = file.filename().generic_string() + " has no valid JSON chunk";
            return false;
        }
        text.resize(length);
        in.read(text.data(), length);
    }else{
        in.clear();
        in.seekg(0);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const GltfDocument::Json json = GltfDocument::Json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object() || !json.contains("asset")){
        error = file.filename().generic_string() + " is not valid glTF JSON";
        return false;
    }
    std::error_code ec;
    out.fileBytes = (uint64_t)fs::file_size(file, ec);
    std::vector<fs::path> extra;
    std::string ignored;
    if (ModelCooker::sourceFiles(file, extra, ignored))
        for (const fs::path& buffer : extra){
            out.buffers.push_back(buffer.lexically_relative(file.parent_path()).generic_string());
            out.fileBytes += (uint64_t)fs::file_size(buffer, ec);
        }
    for (const char* key : {"extensionsRequired", "extensionsUsed"}){
        if (const GltfDocument::Json* list = GltfDocument::arrayOf(json, key))
            for (const auto& item : *list)
                if (item.is_string())
                    (key[10] == 'R' ? out.requiredExtensions : out.usedExtensions).push_back(item.get<std::string>());
    }
    auto sizeOf = [&](const char* key){
        const GltfDocument::Json* list = GltfDocument::arrayOf(json, key);
        return list ? (int)list->size() : 0;
    };
    out.meshes = sizeOf("meshes");
    out.materials = sizeOf("materials");
    out.nodes = sizeOf("nodes");
    out.animations = sizeOf("animations");
    out.skinned = sizeOf("skins") > 0;
    const GltfDocument::Json* accessors = GltfDocument::arrayOf(json, "accessors");
    auto accessor = [&](const GltfDocument::Json& object, const char* key, size_t& count, size_t& elementSize){
        size_t index = 0;
        if (!accessors || !GltfDocument::getIndex(object, key, index) || index >= accessors->size())
            return false;
        const GltfDocument::Json& a = (*accessors)[index];
        count = a.value("count", (size_t)0);
        elementSize = (size_t)gltf::componentSize(a.value("componentType", 0)) * (size_t)gltf::componentCount(a.value("type", std::string()));
        return true;
    };
    std::set<size_t> vertexAccessors, positionAccessors, indexAccessors;
    if (const GltfDocument::Json* materials = GltfDocument::arrayOf(json, "materials"))
        for (const auto& material : *materials)
            out.blended = out.blended || material.value("alphaMode", std::string()) == "BLEND";
    if (const GltfDocument::Json* meshes = GltfDocument::arrayOf(json, "meshes")){
        for (const auto& mesh : *meshes){
            if (!mesh.contains("primitives") || !mesh["primitives"].is_array())
                continue;
            for (const auto& primitive : mesh["primitives"]){
                out.primitives++;
                size_t vertexCount = 0, elementSize = 0;
                if (primitive.contains("attributes") && primitive["attributes"].is_object()){
                    for (auto it = primitive["attributes"].begin(); it != primitive["attributes"].end(); ++it){
                        size_t index = 0;
                        if (!GltfDocument::getIndex(primitive["attributes"], it.key().c_str(), index))
                            continue;
                        vertexAccessors.insert(index);
                        if (it.key() == "POSITION"){
                            positionAccessors.insert(index);
                            accessor(primitive["attributes"], "POSITION", vertexCount, elementSize);
                        }
                    }
                }
                if (primitive.contains("targets") && primitive["targets"].is_array()){
                    out.morphTargets = std::max(out.morphTargets, (int)primitive["targets"].size());
                    for (const auto& target : primitive["targets"])
                        if (target.is_object())
                            for (auto it = target.begin(); it != target.end(); ++it)
                                if (it->is_number_unsigned() || it->is_number_integer())
                                    vertexAccessors.insert(it->get<size_t>());
                }
                const int mode = primitive.value("mode", 4);
                size_t indexCount = 0;
                if (accessor(primitive, "indices", indexCount, elementSize)){
                    indexAccessors.insert(primitive["indices"].get<size_t>());
                    if (elementSize == 4 && vertexCount <= 65535)
                        out.wideIndices = true;
                }else if (mode == 4){
                    indexCount = vertexCount;
                    out.unindexed = true;
                }
                if (mode == 4)
                    out.triangles += (long long)(indexCount / 3);
            }
        }
    }
    for (size_t index : positionAccessors)
        out.vertices += (long long)(*accessors)[index].value("count", (size_t)0);
    for (size_t index : vertexAccessors){
        if (!accessors || index >= accessors->size())
            continue;
        const auto& a = (*accessors)[index];
        const size_t elementSize = (size_t)gltf::componentSize(a.value("componentType", 0)) * (size_t)gltf::componentCount(a.value("type", std::string()));
        out.vertexBytes += ((elementSize + 3) & ~size_t(3)) * a.value("count", (size_t)0);
    }
    for (size_t index : indexAccessors){
        const auto& a = (*accessors)[index];
        out.indexBytes += (uint64_t)std::max(2, gltf::componentSize(a.value("componentType", 0))) * a.value("count", (size_t)0);
    }
    return true;
}

namespace {

    // an OBJ's surface record in the model cache, beside the cooks' .glb and .json
    constexpr const char* kObjSurfaceSuffix = ".obj.json";

}

bool editor::readObjHeader(const fs::path& file, ModelHeader& out, std::string& error, ModelCookCache* cache){
    out = ModelHeader();
    std::error_code ec;
    const uintmax_t bytes = fs::file_size(file, ec);
    const auto written = ec ? fs::file_time_type() : fs::last_write_time(file, ec);
    if (ec){
        error = "cannot read " + file.filename().generic_string();
        return false;
    }
    // the last reading of each file: the Audit builds its rows again every few seconds
    struct Kept { uintmax_t bytes = 0; fs::file_time_type written; ModelHeader header; };
    static std::mutex mutex;
    static std::map<std::string, Kept> kept;
    const std::string key = file.lexically_normal().generic_string();
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = kept.find(key);
        if (it != kept.end() && it->second.bytes == bytes && it->second.written == written){
            out = it->second.header;
            return true;
        }
    }
    auto keep = [&](){
        std::lock_guard<std::mutex> lock(mutex);
        kept[key] = {bytes, written, out};
    };
    // the project's cache: what another run (the editor, check) measured of these bytes
    std::string cacheKey;
    if (cache && cache->isOpen()){
        std::string sha;
        if (cache->sourceHash(file, {}, sha)){
            cacheKey = htmlui::compat::sha256Hex("jasperengine-obj-surface\nversion " + std::to_string(kObjSurfaceVersion) + "\nsource " + sha + "\n");
            Json record;
            if (cache->loadRecord(cacheKey, kObjSurfaceSuffix, record) && record.value("version", 0) == kObjSurfaceVersion){
                out.fileBytes = (uint64_t)bytes;
                out.meshes = 1;
                out.triangles = record.value("triangles", 0LL);
                out.vertices = record.value("vertices", 0LL);
                out.vertexBytes = record.value("vertexBytes", (uint64_t)0);
                out.indexBytes = record.value("indexBytes", (uint64_t)0);
                for (const char* name : {"openMeshes", "holedMeshes"})
                    if (record.contains(name) && record[name].is_array())
                        for (const auto& line : record[name])
                            if (line.is_string())
                                (name[0] == 'o' ? out.openMeshes : out.holedMeshes).push_back(line.get<std::string>());
                keep();
                return true;
            }
        }
    }
    std::ifstream in(file, std::ios::binary);
    if (!in){
        error = "cannot read " + file.filename().generic_string();
        return false;
    }
    // the geometry only: the .mtl names materials, which neither count nor change a triangle
    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> materials;
    std::string warn, err;
    if (!tinyobj::LoadObj(&attrib, &shapes, &materials, &warn, &err, &in, nullptr)){
        error = file.filename().generic_string() + " is not a readable OBJ" + (err.empty() ? std::string() : ": " + err);
        return false;
    }
    auto inRange = [](int index, size_t width, size_t size){ return index >= 0 && (size_t)index * width + width <= size; };
    std::vector<float> positions;
    std::set<std::tuple<int, int, int>> vertices;
    size_t corners = 0;
    for (const tinyobj::shape_t& shape : shapes){
        size_t offset = 0;
        for (const unsigned int count : shape.mesh.num_face_vertices){
            const size_t face = count;
            bool valid = offset + face <= shape.mesh.indices.size();
            for (size_t v = 0; valid && v < face; v++)
                valid = inRange(shape.mesh.indices[offset + v].vertex_index, 3, attrib.vertices.size());
            if (valid){
                corners += face;
                for (size_t v = 0; v < face; v++){
                    const tinyobj::index_t& index = shape.mesh.indices[offset + v];
                    // loadOBJ welds the corners whose every value is the same: one per index triple here
                    vertices.emplace(index.vertex_index, inRange(index.texcoord_index, 2, attrib.texcoords.size()) ? index.texcoord_index : -1,
                                     inRange(index.normal_index, 3, attrib.normals.size()) ? index.normal_index : -1);
                    if (face == 3)
                        positions.insert(positions.end(), attrib.vertices.begin() + (std::ptrdiff_t)index.vertex_index * 3,
                                         attrib.vertices.begin() + (std::ptrdiff_t)index.vertex_index * 3 + 3);
                }
            }
            offset += face;
        }
    }
    out.fileBytes = (uint64_t)bytes;
    out.meshes = 1;
    out.triangles = (long long)(positions.size() / 9);
    out.vertices = (long long)vertices.size();
    // position, texture coordinate, normal and colour as floats; 16-bit indices while they reach
    out.vertexBytes = (uint64_t)vertices.size() * 48u;
    out.indexBytes = (uint64_t)corners * (vertices.size() > 65536 ? 4u : 2u);
    const MeshSurfaceStats stats = ModelCooker::measureSurface(positions, std::vector<float>(), 0.0f);
    if (stats.openEdges > 0){
        out.openMeshes.push_back(ModelCooker::openSurfaceLine(file.stem().generic_string(), stats));
        if (stats.holed())
            out.holedMeshes.push_back(out.openMeshes.back());
    }
    keep();
    if (!cacheKey.empty()){
        // a cache that cannot be written measures again next time: nothing else depends on it
        std::string ignored;
        cache->storeRecord(cacheKey, kObjSurfaceSuffix, {{"version", kObjSurfaceVersion}, {"triangles", out.triangles}, {"vertices", out.vertices},
                           {"vertexBytes", out.vertexBytes}, {"indexBytes", out.indexBytes}, {"openMeshes", out.openMeshes},
                           {"holedMeshes", out.holedMeshes}}, ignored);
    }
    return true;
}
