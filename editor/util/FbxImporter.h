// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace tinygltf {
    class Model;
}

namespace jasperengine::editor {

    // The nodes of a model as a reimport pairs the placed GameObjects with them (ModelLoadCmd::keepParts):
    // by node, its name, children, whether it has a mesh and a skin; the root a Collapse Single
    // Root import marks (-1 without), and the file's skin and animation counts
    struct ModelImportNodes {
        std::vector<std::string> names;
        std::vector<std::vector<int>> children;
        std::vector<bool> meshes;
        std::vector<bool> skinned;
        int collapsedRoot = -1;
        size_t skins = 0;
        size_t animations = 0;

        bool sameNodes(const ModelImportNodes& other) const;
    };

    // Converts an FBX into a .glb, which the engine loads in its place
    class FbxImporter {
    public:
        enum class State {
            UpToDate,
            Missing,
            Stale // the FBX or one of its textures changed
        };

        struct Result {
            bool success = false;
            std::string error;
            std::vector<std::string> warnings;
            // what the Console tells without a warning: the submeshes a reimport moved (spec S94 F42)
            std::vector<std::string> notes;
            // A reimport that changed where the nodes stand (Collapse Single Root turned on or off,
            // spec S94 F51): the node GameObject paths under the model that moved, the old and the
            // new ("" is the model's own GameObject), and the node that is the model now (or was),
            // whose own transform the model's Transform stands for (or no longer does)
            struct Relayout {
                bool changed = false;
                bool collapsed = false;         // the new import collapses a root
                std::string rootName;           // the collapsed root (the new import's, or the old one's)
                std::vector<double> rootTranslation, rootRotation, rootScale;   // its own values (glTF)
                std::vector<std::pair<std::string, std::string>> paths;
            };
            Relayout relayout;
        };

        // The model import settings the conversion reads from the FBX's meta sidecar (spec S94 F40,
        // F43): Rest Pose and its Take, and whether a Smoothness Source wants smoothing groups; and
        // the project's FBX Submesh Order (S94 F42)
        struct Options {
            bool firstFrameRestPose = false;
            std::string restPoseTake;   // empty: the first take
            bool smoothingGroups = false;
            // Used Materials (projects made before S94): the submeshes are the used material slots
            // in order, so an empty slot shifts the ones after it; else submesh i is slot i
            bool usedMaterialsOrder = false;
            // Collapse Single Root (spec S94 F51): the model's sidecar's, else the project's
            bool collapseSingleRoot = false;

            // stable text of what differs from the defaults, empty for the defaults
            std::string canonical() const;
        };
        static Options readOptions(const std::filesystem::path& fbxPath);
        // The open project's FBX Submesh Order (Project Settings > Mesh, S94 F42): true is Used
        // Materials. The open project sets it; a change makes every FBX import stale.
        static void setDefaultUsedMaterialsOrder(bool usedMaterials);

        static bool isFbxFile(const std::filesystem::path& path);

        static State getState(const std::filesystem::path& fbxPath, const std::filesystem::path& glbPath,
                              const std::filesystem::path& assetsRoot);

        // What the model parts of an import come from: the FBX contents, the version of the parts and
        // the options that change them
        static std::string getSourceId(const std::filesystem::path& fbxPath);
        // The source id a loaded model was imported from, empty when it is no import
        static std::string getImportId(const tinygltf::Model& model);
        // The id, as it reads now, of parts saved before the FBX Submesh Order existed (S94 F42):
        // an id without options came from the Used Materials order, the only one then. An id with
        // options is returned as it is.
        static std::string legacySourceId(const std::string& sourceId);
        // Whether a loaded model is a parse of the .glb as it is now
        static bool isCurrentImport(const tinygltf::Model& model, const std::filesystem::path& glbPath);
        // The nodes of a .glb (its JSON alone), and of a loaded model, read the same way
        static bool readNodes(const std::filesystem::path& glbPath, ModelImportNodes& out);
        static void readNodes(const tinygltf::Model& model, ModelImportNodes& out);

        // The warnings of the import that made the .glb (its import report), in the order they came
        static std::vector<std::string> getImportWarnings(const std::filesystem::path& glbPath);
        // One Console line for an import's warnings (S98 REQ-34): the missing textures counted
        // and named (two, then "+N"), the textures whose tiling/offset is dropped counted, the rest
        // counted; empty without warnings
        static std::string summarizeWarnings(const std::string& fileName, const std::vector<std::string>& warnings);

        // Textures the .glb links that no longer exist
        static std::vector<std::filesystem::path> findMissingLinkedFiles(const std::filesystem::path& fbxPath,
                                                                         const std::filesystem::path& glbPath);
        // The files the import links by URI (textures inside the assets folder): an export that
        // ships the import ships them beside it (S98 REQ-9)
        static std::vector<std::filesystem::path> findLinkedFiles(const std::filesystem::path& fbxPath,
            const std::filesystem::path& glbPath);

        // The Material Creation Mode of the FBX models whose sidecar sets none (Project Settings >
        // Mesh, S98 REQ-44): false is None. The open project sets it; a change makes their imports stale.
        static void setDefaultCreatesMaterials(bool materials);
        // The Collapse Single Root of the FBX models whose sidecar sets none (Project Settings >
        // Mesh, spec S94 F51). The open project sets it; a change makes their imports stale.
        static void setDefaultCollapsesSingleRoot(bool collapse);
        // The Relayout of the FBX's last reimport, when that one moved its nodes (a later import that
        // moves nothing drops it). firstReport says whether this is the first ask with it (the
        // Console tells it once); take removes it (an MCP call reports what its own change did).
        static bool getRelayout(const std::filesystem::path& fbxPath, Result::Relayout& out, bool* firstReport = nullptr);
        static bool takeRelayout(const std::filesystem::path& fbxPath, Result::Relayout& out);

        // Textures inside assetsRoot are linked, others embedded. An up-to-date .glb is kept unless forced.
        // The FBX's Material Creation Mode (its sidecar's import.modelImporter) decides whether
        // materials are made; a change of it makes the .glb stale.
        static Result import(const std::filesystem::path& fbxPath, const std::filesystem::path& glbPath,
                             const std::filesystem::path& assetsRoot, bool force = false);
    };

}
