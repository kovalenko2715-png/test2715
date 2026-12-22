// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AssetTypes.h"
#include "asset/ExcludedFolders.h"
#include "io/watch/FileWatcher.h"

#include <algorithm>
#include <cctype>
#include <system_error>

using namespace jasperengine;
namespace fs = std::filesystem;

namespace {

    struct Row {
        editor::AssetTypeInfo info;
        std::vector<std::string> extensions;
    };

    using editor::AssetIdentity;
    using editor::AssetPathBase;

    // docs/specs/S04-asset-identity.md §6.1
    const std::vector<Row>& rows() {
        static const std::vector<Row> table = {
            {{AssetType::Prefab, AssetIdentity::InFile, AssetPathBase::Project, false, false}, {".prefab"}},
            {{AssetType::Scene, AssetIdentity::InFile, AssetPathBase::Project, false, false}, {".scene"}},
            {{AssetType::Material, AssetIdentity::InFile, AssetPathBase::Project, false, false}, {".material"}},
            {{AssetType::Texture, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false},
                {".png", ".jpg", ".jpeg", ".bmp", ".tga", ".gif", ".hdr", ".exr", ".psd", ".psb", ".tif", ".tiff", ".pic", ".pnm", ".svg"}},
            {{AssetType::Model, AssetIdentity::Sidecar, AssetPathBase::Assets, true, false}, {".gltf", ".glb", ".obj", ".fbx"}},
            {{AssetType::Audio, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".wav", ".ogg", ".mp3", ".flac"}},
            {{AssetType::Font, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".ttf", ".otf", ".ttc", ".bitmapfont", ".fnt"}},
            {{AssetType::UIDocument, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".html", ".htm", ".rml"}},
            {{AssetType::Stylesheet, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".css", ".rcss"}},
            {{AssetType::Shader, AssetIdentity::Sidecar, AssetPathBase::Project, false, false}, {".vert", ".frag", ".glsl"}},
            {{AssetType::Script, AssetIdentity::Sidecar, AssetPathBase::Project, false, false},
                {".lua", ".cpp", ".cc", ".cxx", ".h", ".hh", ".hpp", ".hxx"}},
            {{AssetType::Data, AssetIdentity::Sidecar, AssetPathBase::Assets, false, true}, {".json", ".txt", ".csv", ".xml", ".bytes", ".inputactions"}},
            {{AssetType::ColorLut, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".cube"}},
            {{AssetType::ParticleEffect, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".particles"}},
            {{AssetType::NoiseGraph, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".noisegraph"}},
            // animation clips keep their GUID in their own JSON ("guid", AnimationClipIO), as the
            // engine's YAML assets do; pose animations have a meta like other data files
            {{AssetType::AnimationClip, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".anim"}},
            {{AssetType::PoseAnimation, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".poseanim"}},
            // Vertex Animations as clips (their JSON "guid"); the generated "<x>.vat.glb" beside one
            // is a model with a meta like any other
            {{AssetType::VertexAnimation, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".vat"}},
            {{AssetType::NavMesh, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".navmesh"}},
            {{AssetType::NavGrid, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".navgrid"}},
            {{AssetType::VoxelVolume, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".voxelvolume"}},
            // the Animator's assets (S21) keep their GUID in their JSON like clips
            {{AssetType::AnimatorController, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".controller"}},
            {{AssetType::AvatarMask, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".mask"}},
            {{AssetType::TreeData, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".jetrees"}},
            {{AssetType::AnimationMontage, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".montage"}},
            // the pixel-art family's assets (PIXEL-ART-LEDGER.md)
            // its ramps are sub-assets ("<file>.palette#ramp:<name>", a texture strip)
            {{AssetType::Palette, AssetIdentity::Sidecar, AssetPathBase::Assets, true, false}, {".palette"}},
            // Aseprite files (S44): a meta beside them, their outputs are sub-assets
            {{AssetType::AsepriteSprite, AssetIdentity::Sidecar, AssetPathBase::Assets, true, false}, {".aseprite", ".ase"}},
            // Sprite Atlases (S45): their GUID in their JSON, as clips; pages have derived GUIDs, no sub-assets
            {{AssetType::SpriteAtlas, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".spriteatlas"}},
            // Tilesets (S50): the file holds no GUID, its .meta does
            {{AssetType::Tileset, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".tileset"}},
            // Sound Events (S37): the file holds no GUID, its .meta does
            {{AssetType::SoundEvent, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".soundevent"}},
            // a Procedural Material's node graph (S90): the GUID in its JSON, baked in the editor, never shipped
            {{AssetType::ProceduralMaterial, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".procmat"}},
            // T4 R48: a folder, one asset; its GUID is in its manifest.yaml and the scan does not enter it
            {{AssetType::TerrainWorld, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".terrainworld"}},
            // Title Art documents (S80) keep their GUID in their JSON; their baked PNGs are Textures
            {{AssetType::TitleArt, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".titleart"}},
            // .mesh assets (S98 F1): binary, so their GUID is in a .meta
            {{AssetType::Mesh, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".mesh"}},
            // String Tables and their translations (game-ui-localization.md R41): JSON with a top-level "guid"
            {{AssetType::StringTable, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".stringtable", ".translation"}},
            // dialogue graphs (dialogue-graphs.md R30): a graph file with a top-level "guid", as .procmat
            {{AssetType::Dialogue, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".dialogue"}},
            // a light's IES Profile (S99): the file holds no GUID, its .meta does
            {{AssetType::IesProfile, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".ies"}},
            // Data Assets (S95 REQ-21): the file holds no GUID, its .meta does
            {{AssetType::DataAsset, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".dataasset"}},
            // one object's vertex colors (V1 R1, R131): a binary file, its GUID in its .meta
            {{AssetType::VertexColors, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".vcolors"}},
            // Fog Profiles (docs/specs/S101-vapor.md R1): the file holds no GUID, its .meta does
            {{AssetType::FogProfile, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".fogprofile"}},
            // a scene's baked lighting (S105 R84): a binary file, its GUID in its .meta
            {{AssetType::LightBake, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".lightbake"}},
            // Tile Rules (docs/specs/S106-level-design.md R10): the file holds no GUID, its .meta does
            {{AssetType::TileRules, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".tilerules"}},
            // the maps the tile import reads (S106 R143): a .meta holds the GUID a linked import
            // follows and the import's settings; their .ldtkl, .tsj and .tsx files stay untracked
            // dependencies of the map
            {{AssetType::MapSource, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".ldtk", ".tmj", ".tmx"}},
            // Visual Effects (docs/specs/VFX-visual-effects.md R105): their GUID in their JSON, as .titleart
            {{AssetType::VisualEffect, AssetIdentity::InFile, AssetPathBase::Assets, false, false}, {".vfx"}},
            // Presets (scene-check-presets-build-content R6): one component's values, editor-only; the
            // file holds no GUID, its .meta does
            {{AssetType::Preset, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".preset"}},
            // Post-processing Profiles (docs/specs/scene-rendering-controls.md R2): the file holds no GUID, its .meta does
            {{AssetType::PostProcessingProfile, AssetIdentity::Sidecar, AssetPathBase::Assets, false, false}, {".postprofile"}},
        };
        return table;
    }

    std::string assetTypeExtension(const fs::path& path) {
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return ext;
    }

    bool isBelow(const fs::path& projectRelative, const fs::path& directory) {
        if (directory.empty() || directory == ".") {
            return true;
        }
        const fs::path relative = projectRelative.lexically_normal().lexically_relative(directory.lexically_normal());
        return !relative.empty() && *relative.begin() != "..";
    }

}

const editor::AssetTypeInfo* editor::AssetTypes::find(const fs::path& projectRelative, const fs::path& assetsDir) {
    if (projectRelative.empty() || isMetaFile(projectRelative) || isExcludedFile(projectRelative)) {
        return nullptr;
    }
    const std::string ext = assetTypeExtension(projectRelative);
    if (ext.empty()) {
        return nullptr;
    }
    for (const Row& row : rows()) {
        if (std::find(row.extensions.begin(), row.extensions.end(), ext) == row.extensions.end()) {
            continue;
        }
        if (row.info.assetsDirOnly && !isBelow(projectRelative, assetsDir)) {
            return nullptr;
        }
        return &row.info;
    }
    return nullptr;
}

const editor::AssetTypeInfo& editor::AssetTypes::info(AssetType type) {
    for (const Row& row : rows()) {
        if (row.info.type == type) {
            return row.info;
        }
    }
    static const AssetTypeInfo unknown{AssetType::Unknown, AssetIdentity::Sidecar, AssetPathBase::Project, false, false};
    return unknown;
}

bool editor::AssetTypes::isMetaFile(const fs::path& path) {
    return assetTypeExtension(path) == metaExtension;
}

fs::path editor::AssetTypes::metaPathFor(const fs::path& assetPath) {
    fs::path meta = assetPath;
    meta += metaExtension;
    return meta;
}

fs::path editor::AssetTypes::assetPathForMeta(const fs::path& metaPath) {
    fs::path asset = metaPath;
    asset.replace_extension();
    return asset;
}

bool editor::AssetTypes::isFolderAsset(const std::string& name) {
    static const std::string extension = ".terrainworld";
    return name.size() > extension.size() && name.compare(name.size() - extension.size(), extension.size(), extension) == 0;
}

fs::path editor::AssetTypes::identityFileOf(const fs::path& assetPath) {
    return isFolderAsset(assetPath.filename().string()) ? assetPath / "manifest.yaml" : assetPath;
}

bool editor::AssetTypes::isSkippedDirectory(const std::string& name) {
    return watch::isExcludedName(name);
}

bool editor::AssetTypes::isNestedProject(const fs::path& directory) {
    std::error_code ec;
    return fs::is_regular_file(directory / "project.yaml", ec);
}

bool editor::AssetTypes::isSkippedDirectoryAt(const fs::path& directory) {
    return isSkippedDirectory(directory.filename().string()) || isNestedProject(directory) ||
           (directory.is_absolute() && ExcludedFolders::isExcluded(directory)) ||
           // the project's top is the folder holding project.yaml
           (isNonAssetTopLevelName(directory.filename().string()) && isNestedProject(directory.parent_path()));
}

bool editor::AssetTypes::isNonAssetTopLevelName(const std::string& name) {
    return name == "Recordings" || name == "EditorSettings";
}

bool editor::AssetTypes::isExcludedFile(const fs::path& projectRelative) {
    const fs::path normal = projectRelative.lexically_normal();
    const std::string name = normal.filename().string();
    if (name.rfind('.', 0) == 0) {
        return true; // hidden files, the S03 atomic-write temporaries among them
    }
    // Recordings and EditorSettings at the project's top hold the recorder's takes and the editor's
    // libraries (swatches, curves, the Title and Visual Effect libraries), never assets (S27 R31): a
    // take or a .vfx Starter saved there must not be given a GUID, indexed or rewritten (VFX R84)
    if (normal.has_parent_path() && isNonAssetTopLevelName(normal.begin()->string())) {
        return true;
    }
    // Excluded Folders: no asset identity there (no .meta written or read)
    if (ExcludedFolders::isExcludedRelative(normal.generic_string())) {
        return true;
    }
    // In the project root only: what the editor generates or owns there
    if (normal.has_parent_path() && normal.parent_path() != ".") {
        return false;
    }
    return name == "project.yaml" || name == "CMakeLists.txt" || name == "ProjectBuild.cmake" ||
           name == "compile_commands.json";
}

std::vector<std::string> editor::AssetTypes::extensions(AssetType type) {
    for (const Row& row : rows()) {
        if (row.info.type == type) {
            return row.extensions;
        }
    }
    return {};
}
