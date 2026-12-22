// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What the project does with each model (spec S53 R10, R11, R20, R22), read from the scene and
// prefab files (each parsed again only when it changed) and the project's scripts:
//   - the submeshes a scene draws blended (a blend override): the cook keeps their triangle order;
//   - the models a scene paints with vertex colors: the cook keeps their vertex and triangle order;
//   - the runtime readers of a model's CPU copy (Read/Write Automatic): a Mesh Collider or a
//     convex hull from its mesh, a navigation surface baking at runtime, a particle mesh shape,
//     runtime LOD building, a skinned mesh (poses and retargeting read its vertices) and the
//     scripts that call a mesh-reading API (createMeshCollider, createConvexHullCollider, a
//     navigation bake);
//   - the scenes using it and how many GameObjects (the Audit's Used In, the scene scope).
// Main thread.

#pragma once

#include "model/ModelImportSettings.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor {

    class Project;

    struct ModelDocumentUse {
        std::string document;           // project-relative .scene or .prefab
        bool scene = true;              // false: a prefab
        int objects = 0;                // GameObjects with a Model of the file
        bool lodEnabled = false;        // the scene draws mesh LOD
        std::set<int> blendedSubmeshes; // submesh indices a blend override marks
        bool painted = false;           // a GameObject of it has Vertex Colors (V1 R9)
    };

    struct ModelUsage {
        std::vector<ModelDocumentUse> documents;
        // why its CPU copy is read at runtime ("Mesh Collider on Rock in scenes/Main.scene")
        std::vector<std::string> readers;

        int objects() const;
        // the cook's blended set: a submesh index of every mesh
        std::set<std::pair<int, int>> blended() const;
        // the cook's painted set (V1 R9, D11): every primitive, once a GameObject paints the model
        // (its .vcolors file may gain a target with no change to the document)
        std::set<std::pair<int, int>> painted() const;
        // a scene using it draws mesh LOD
        bool anyLod() const;
    };

    // Read/Write's outcome for one model and platform
    struct ModelReadWriteDecision {
        bool keep = true;
        std::vector<std::string> reasons;   // empty when released
    };

    class ModelUsageIndex {
    public:
        static ModelUsageIndex& get();
        ModelUsageIndex();
        ~ModelUsageIndex();
        ModelUsageIndex(const ModelUsageIndex&) = delete;
        ModelUsageIndex& operator=(const ModelUsageIndex&) = delete;

        // reads the documents and scripts changed since the last call (cheap when none did)
        void refresh(Project& project);
        // The same, the files read on a worker: true once the index is current (nothing changed, or
        // what changed has been read); false while a read runs (call again a later frame). What
        // decides from the index (a model's cook) waits for true: the same answers, later (#515: the
        // first refresh read every scene and prefab in one frame)
        bool refreshInBackground(Project& project);
        void clear();

        // `assetPath` is asset-relative ("models/rock.glb")
        ModelUsage usageOf(const std::string& assetPath) const;
        // "scripts/Spawner.lua calls createMeshCollider"
        const std::vector<std::string>& scriptReaders() const { return scripts; }
        // the documents the index read, project-relative
        std::vector<std::string> documents() const;
        // every model a document uses, asset-relative
        std::vector<std::string> modelsOf(const std::string& document) const;

        // Read/Write (R11): kept when the setting is On or something at runtime reads it.
        // `skinned` and `bakedLevels` come from the model's file and its cook.
        ModelReadWriteDecision decideReadWrite(const std::string& assetPath, ModelReadWrite setting, ScriptMeshData scripts,
                                               bool skinned, bool bakedLevels) const;
        // the same over a snapshot (an export's thread)
        static ModelReadWriteDecision decide(const ModelUsage& usage, const std::vector<std::string>& scriptReaders, ModelReadWrite setting,
                                             ScriptMeshData scripts, bool skinned, bool bakedLevels);

    private:
        struct Document {
            uint64_t serial = 0;   // the project file list's, when it vouches (unchanged: not stated)
            int64_t stamp = 0;
            uint64_t size = 0;
            bool scene = true;
            bool lodEnabled = false;
            // model (asset-relative) -> its use here
            std::map<std::string, ModelDocumentUse> models;
            std::map<std::string, std::vector<std::string>> readers;
        };
        struct Script {
            uint64_t serial = 0;
            int64_t stamp = 0;
            uint64_t size = 0;
            std::vector<std::string> calls;
        };
        std::map<std::string, Document> docs;           // project-relative path
        std::map<std::string, Script> scriptFiles;
        std::vector<std::string> scripts;
        std::filesystem::path root;

        // what a refresh reads: the files that changed since the last, and every file seen
        struct Read {
            std::string relative;
            std::filesystem::path path;
            uint64_t serial = 0;
            bool document = true;
            Document doc;
            Script script;
        };
        struct Plan {
            std::vector<Read> reads;
            std::set<std::string> seenDocs, seenScripts;
        };
        struct Pending;
        std::shared_ptr<Pending> pending;

        Plan plan(Project& project, bool barrier);
        // (any thread: the project's paths only)
        static void read(Project& project, Plan& plan);
        void apply(Project& project, Plan& plan);
        void finishPending(Project* project, bool wait);
        static void readDocument(Project& project, const std::filesystem::path& absolute, const std::string& relative, Document& out,
                                 std::map<std::string, std::string>& modelPaths);
        static std::string modelAssetPath(Project& project, const std::string& filename, std::map<std::string, std::string>& modelPaths);
    };

}
