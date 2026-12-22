// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A model's numbers from its glTF JSON alone (spec S53 R20, R22): triangles, vertices and bytes
// from the accessors' counts and types, never a buffer. A whole project's models are read this
// way at the cost of their JSON chunks (the Audit window, inspect_models).

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class ModelCookCache;

    struct ModelHeader {
        long long triangles = 0;
        long long vertices = 0;
        uint64_t vertexBytes = 0;
        uint64_t indexBytes = 0;
        int meshes = 0;
        int primitives = 0;
        int materials = 0;
        int nodes = 0;
        int animations = 0;
        int morphTargets = 0;
        bool skinned = false;
        bool unindexed = false;             // a triangle primitive without indices
        bool wideIndices = false;           // 32-bit indices on a primitive 16 bits would reach
        bool blended = false;               // a material drawn BLEND
        std::vector<std::string> requiredExtensions;
        std::vector<std::string> usedExtensions;
        std::vector<std::string> buffers;   // external buffer files, relative to the model
        uint64_t fileBytes = 0;             // the file and its external buffers
        // an OBJ's surface checks, as a cook records a glTF's (ModelCookRecord::openMeshes,
        // holedMeshes): no cook measures an OBJ
        std::vector<std::string> openMeshes;
        std::vector<std::string> holedMeshes;
    };

    // `file` is a .gltf or .glb; false with the reason when it is not readable glTF
    bool readModelHeader(const std::filesystem::path& file, ModelHeader& out, std::string& error);
    // An .obj, read as MeshSystem::loadOBJ reads it (tinyobj's triangles; a face with a position out
    // of range left out) and measured as the one mesh games draw: triangles, vertices (one per
    // distinct position, texture coordinate and normal), bytes as the engine holds them, and its
    // open edges (ModelCooker::measureSurface). Kept by path, size and time: an unchanged file is
    // read once. With `cache` (the project's model cook cache) the reading is also kept there,
    // keyed by the file's bytes and kObjSurfaceVersion: the editor and `check --models` read
    // each other's.
    bool readObjHeader(const std::filesystem::path& file, ModelHeader& out, std::string& error, ModelCookCache* cache = nullptr);

    // bumped when what readObjHeader keeps changes: the measurement or its rule
    // (ModelCooker::measureSurface, MeshSurfaceStats::holed and kHoleSpanShare, openSurfaceLine's
    // words) or the counts; every OBJ is then measured again
    constexpr int kObjSurfaceVersion = 1;

}
