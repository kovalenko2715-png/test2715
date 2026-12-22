// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TextureAOOutput.h"
#include "VertexColorEditorInternal.h"
#include "VertexPaintImages.h"

#include "Project.h"
#include "asset/AssetFileWrite.h"
#include "asset/AssetMeta.h"
#include "asset/AssetTypes.h"
#include "command/CommandHandle.h"
#include "command/type/MultiPropertyCmd.h"
#include "component/InstancedMeshComponent.h"
#include "io/AtomicFile.h"
#include "math/Rect.h"
#include "subsystem/VertexColorScene.h"
#include "texture/MaterialPbr.h"
#include "texture/TextureImportSettings.h"
#include "util/FileUtils.h"
#include "util/SafeWrite.h"
#include "yaml-cpp/yaml.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <vector>

namespace jasperengine::editor::vertexcolor {

namespace fs = std::filesystem;

struct TextureAOOutput {
    fs::path root;
    fs::path file;
    Entity meshEntity = NULL_ENTITY;
    uint32_t submesh = 0;
    std::optional<Material> material;
};

namespace {

    bool textureAOPath(Project& project, const std::string& path, TextureAOOutput& output, std::string& error) {
        const fs::path relative = FileUtils::pathFromUtf8(path);
        if (relative.has_root_path() || relative.extension() != ".png" || path.find_first_of("\\:*?\"<>|") != std::string::npos ||
            std::any_of(path.begin(), path.end(), [](unsigned char ch) { return ch < 32; }) ||
            FileUtils::pathToGenericUtf8(relative) != path) {
            error = "Choose a new .png path relative to the assets folder, such as textures/FloorAO.png.";
            return false;
        }
        for (const fs::path& part : relative) {
            const std::string name = FileUtils::pathToUtf8(part);
            if (name.empty() || name.front() == '.' || name.back() == '.' || name.back() == ' ' || safewrite::isProjectFileName(part)) {
                error = "Use an assets path without hidden folders, '.' or '..'.";
                return false;
            }
        }
        output.root = safewrite::resolvedPath(project.getAssetsPath());
        output.file = project.resolveAssetPath(relative);
        if (output.root.empty() || !project.isInsideAssetsPath(output.file) || project.getAssetDatabase().isReadOnly() ||
            safewrite::resolvedPath(output.file.parent_path()) != (output.root / relative).parent_path()) {
            error = "Choose a writable folder inside assets without symbolic links.";
            return false;
        }
        // A direct import can reach a file that the next project scan skips, or
        // descend into another project's assets. Check every containing folder.
        fs::path directory = project.getAssetsPath();
        for (const fs::path& part : relative.parent_path()) {
            directory /= part;
            if (project.isNonAssetDir(directory) || AssetTypes::isFolderAsset(FileUtils::pathToUtf8(part))) {
                error = "Choose a texture folder outside excluded folders, nested projects and terrain worlds.";
                return false;
            }
        }
        for (const fs::path& target : {output.file, AssetTypes::metaPathFor(output.file)}) {
            if (const std::string refusal = safewrite::scopesRefusal(target); !refusal.empty()) {
                error = refusal;
                return false;
            }
            std::error_code ec;
            const auto status = fs::symlink_status(target, ec);
            if (fs::exists(status)) {
                error = "The AO texture or its .meta already exists. Choose a new .png name.";
                return false;
            }
            if ((ec && ec != std::errc::no_such_file_or_directory) || !project.getAssetDatabase().allowsWritesAt(target)) {
                error = "Cannot create '" + path + "'. Choose a writable assets folder.";
                return false;
            }
        }
        return true;
    }

    std::string textureAOMeta(const Guid& guid) {
        TextureImportSettings settings;
        settings.type = TextureImportType::SingleChannel;
        settings.srgb = false;
        settings.channel = TextureChannel::R;
        settings.quality = TextureCookQuality::None;
        settings.maxSize = 4096;
        YAML::Node import(YAML::NodeType::Map);
        import["textureImporter"] = settings.serialize();
        YAML::Emitter out;
        out << YAML::Flow << import;
        AssetMeta meta;
        meta.guid = guid;
        meta.setSection("import", out.c_str());
        return meta.serialize();
    }

}

std::shared_ptr<TextureAOOutput> prepareTextureAOOutput(Project* project, uint32_t sceneId, Entity entity,
                                                       const TextureAORequest& request, std::string& error) {
    error.clear();
    auto output = std::make_shared<TextureAOOutput>();
    Scene* scene = detail::sceneOf(project, sceneId);
    if (!scene || request.dryRun) {
        error = "Choose a mesh in an open scene to write an AO texture.";
        return nullptr;
    }
    if (!textureAOPath(*project, request.path, *output, error)) return nullptr;
    if (!request.assign) return output;

    for (const vc::SceneTarget& target : vc::sceneTargets(scene, entity)) {
        if (target.key != request.key) continue;
        Rect drawn;
        bool receiveLights = false;
        const Material* material = litPaintMaterial(scene, target.meshEntity, target.submesh, &drawn, &receiveLights);
        const auto* instances = scene->findComponent<InstancedMeshComponent>(target.meshEntity);
        if (!material) {
            error = "AO assignment requires built-in Lit. Use Lit or export without assignment.";
        } else if (!receiveLights) {
            error = "Enable Receive Lights on the target mesh to use the AO texture, or export without assignment.";
        } else if (material->name.isSet() || project->isMaterialFileLinked(sceneId, target.meshEntity, target.submesh)) {
            error = "The material is linked. Unlink it or export without assignment.";
        } else if (!material->occlusionTexture.empty() || !material->occlusionTexture.getPath().empty() ||
                   !material->occlusionTexture.getPathGuid().isNull()) {
            error = "Occlusion Texture is in use. Clear the slot first or export without assignment to keep the current map.";
        } else if (material->stochasticTiling) {
            error = "Stochastic Tiling moves the AO samples. Turn it off or export without assignment.";
        } else if (request.uvSet == 0 && (drawn != Rect(0, 0, 1, 1) || material->pbr->hex.enabled)) {
            error = "UV0 is transformed or tiled. Use UV1, reset the texture transform and Hex Tiling, or export without assignment.";
        } else if (instances && instances->enabled && std::any_of(instances->instances.begin(), instances->instances.end(), [](const InstanceData& instance) {
            return Rect(0, 0, 1, 1) != instance.textureRect;
        })) {
            error = "An instance texture rectangle transforms both UV sets. Reset the instance rectangles or export without assignment.";
        } else {
            output->meshEntity = target.meshEntity;
            output->submesh = target.submesh;
            output->material = *material;
            return output;
        }
        return nullptr;
    }
    error = "The AO target is no longer available. Select a loaded mesh part.";
    return nullptr;
}

bool commitTextureAOOutput(Project* project, uint32_t sceneId, Entity entity, const TextureAORequest& request,
                           const TextureAOOutput& output, const std::string& png, std::string& error) {
    const auto now = prepareTextureAOOutput(project, sceneId, entity, request, error);
    if (!now) return false;
    if (now->root != output.root || now->file != output.file || now->meshEntity != output.meshEntity ||
        now->submesh != output.submesh || now->material != output.material) {
        error = "The AO destination or material changed during baking. Check the target and bake again.";
        return false;
    }
    const Guid guid = Guid::parse(AssetDatabase::generateGuid());
    auto change = std::make_unique<MultiPropertyCmd>();
    if (output.material) {
        Texture texture(request.path);
        texture.setPathGuid(0, guid);
        texture.setWrapU(TextureWrap::CLAMP_TO_EDGE);
        texture.setWrapV(TextureWrap::CLAMP_TO_EDGE);
        auto redraw = [project, sceneId]() {
            if (SceneProject* scene = detail::sceneProjectOf(project, sceneId)) scene->needUpdateRender = true;
        };
        // The map and its UV set share a model override. Writing the whole material
        // would also keep every unrelated field across a model reimport or undo.
        const std::string prefix = "submeshes[" + std::to_string(output.submesh) + "].material.";
        if (now->material->occlusionTexCoord != request.uvSet) {
            change->addPropertyCmd<int>(project, sceneId, output.meshEntity, ComponentType::MeshComponent,
                                        prefix + "occlusionTexCoord", request.uvSet);
        }
        change->addPropertyCmd<Texture>(project, sceneId, output.meshEntity, ComponentType::MeshComponent,
                                        prefix + "occlusionTexture", texture, redraw);
    }

    // Only the pinned assets root is trusted. Stage both files there, then publish
    // through held folder handles without replacing a file or following a new link.
    const fs::path& root = output.root;
    const fs::path file = root / FileUtils::pathFromUtf8(request.path);
    const fs::path meta = AssetTypes::metaPathFor(file);
    const std::string metadata = textureAOMeta(guid);
    const fs::path stagedPng = io::makeTemporarySiblingPath(root / (guid.str() + ".png"));
    const fs::path stagedMeta = io::makeTemporarySiblingPath(root / (guid.str() + ".meta"));
    std::vector<fs::path> folders;
    if (!safewrite::createDirectoriesBeneath(root, file.parent_path(), error, &folders)) return false;
    io::AtomicWriteOptions options;
    options.createOnly = true;
    options.createDirectories = false;
    options.shouldCancel = request.cancelled;
    auto stage = [&](const fs::path& temporary, const std::string& bytes) {
        const io::WriteResult result = io::writeFileAtomic(temporary, bytes, options);
        if (result.ok()) return true;
        error = result.error == io::WriteError::Cancelled ? "AO texture bake cancelled." :
                "Could not write '" + request.path + "': " + io::describeWriteError(result);
        return false;
    };
    bool pngPending = stage(stagedPng, png);
    bool metaPending = pngPending && stage(stagedMeta, metadata);
    if (metaPending && request.cancelled && request.cancelled()) {
        error = "AO texture bake cancelled.";
    } else if (metaPending && safewrite::renameBeneath(root, stagedMeta, meta, error)) {
        metaPending = false;
        if (safewrite::renameBeneath(root, stagedPng, file, error)) {
            pngPending = false;
            CommandHistory* history = output.material ? CommandHandle::get(sceneId) : nullptr;
            if (!output.material || (history && history->addCommandNoMerge(change.release()))) {
                if (history) history->renameTop("Assign Baked AO Texture");
                project->onAssetFilesChanged(project->getAssetDatabase().importAssets(output.file));
                return true;
            }
            error = "Occlusion Texture could not be assigned. Check the material or export without assignment.";
        }
        // A competing creator may own the other name. Only retract bytes we published.
        auto retract = [&](const fs::path& path, const std::string& expected) {
            std::error_code ec;
            std::string actual, why;
            if (safewrite::resolvedPath(path) != path || !fs::is_regular_file(fs::symlink_status(path, ec)) ||
                fs::file_size(path, ec) != expected.size() || !assetio::readFile(path, actual) || actual != expected) return;
            if (!safewrite::removeFileBeneath(root, path, why)) error += " " + why;
        };
        if (!pngPending) retract(file, png);
        retract(meta, metadata);
    }
    std::string ignored;
    if (metaPending) safewrite::removeFileBeneath(root, stagedMeta, ignored);
    if (pngPending) safewrite::removeFileBeneath(root, stagedPng, ignored);
    for (auto it = folders.rbegin(); it != folders.rend(); ++it) safewrite::removeEmptyDirBeneath(root, *it, ignored);
    return false;
}

}
