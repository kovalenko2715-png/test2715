// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ParticleEffectEdit.h"

#include "Project.h"
#include "Scene.h"
#include "StreamPreserved.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/ParticleEffectAssetCmd.h"
#include "command/type/PropertyCmd.h"
#include "component/ParticleSystemComponent.h"
#include "particles/ParticleEffectCodec.h"
#include "particles/ParticleEffectLibrary.h"
#include "texture/TextureFilterMode.h"
#include "texture/TextureImportSettings.h"
#include "util/AssetDatabase.h"

#include <filesystem>
#include <map>
#include <memory>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

bool ParticleEffectEdit::readAsset(const std::string& assetPath, particles::ParticleEffectDocument& document,
                                   std::vector<particles::Diagnostic>* diagnostics) {
    const particles::EffectAsset& asset = particles::ParticleEffectLibrary::get(assetPath);
    if (diagnostics) *diagnostics = asset.diagnostics;
    if (!asset.document) return false;
    document = *asset.document;
    // the fallback chain through the other files (docs/specs/particle-limits-paths-skinned-shape.md R5)
    if (diagnostics) {
        for (particles::Diagnostic& d : particles::ParticleEffectLibrary::fallbackDiagnostics(assetPath, document)) diagnostics->push_back(std::move(d));
    }
    return true;
}

bool ParticleEffectEdit::read(Scene* scene, Entity entity, particles::ParticleEffectDocument& document,
                              std::vector<particles::Diagnostic>* diagnostics) {
    const ParticleSystemComponent* found = scene ? scene->findComponent<ParticleSystemComponent>(entity) : nullptr;
    if (!found) {
        if (diagnostics) *diagnostics = {{particles::Diagnostic::Severity::Error, "$", "no Particle System on this GameObject"}};
        return false;
    }
    const ParticleSystemComponent& particles = *found;
    if (!particles.effect.empty()) {
        return readAsset(particles.effect.path, document, diagnostics);
    }
    const YAML::Node authored = StreamSave::standIn(scene, entity, ComponentType::ParticleSystemComponent, "inlineEffect");
    if (authored && authored.IsScalar()) {
        if (diagnostics) {
            particles::Diagnostic kept{particles::Diagnostic::Severity::Error, "$",
                "the inline effect did not read when its scene was loaded: the file keeps it, this GameObject holds the default effect, "
                "and an edit from it would write defaults over the effect"};
            kept.code = "inline_effect_kept";
            kept.fix = "correct the value below in the scene file and open the scene again, or replace the effect whole "
                       "(create_particle_effect, then set_particle_effect)";
            diagnostics->clear();
            diagnostics->push_back(std::move(kept));
            particles::ParticleEffectDocument unread;
            std::vector<particles::Diagnostic> why;
            particles::ParticleEffectCodec::read(authored.Scalar(), unread, why);
            for (particles::Diagnostic& d : why) {
                if (d.severity == particles::Diagnostic::Severity::Error) diagnostics->push_back(std::move(d));
            }
        }
        return false;
    }
    document = particles.inlineEffect;
    if (diagnostics) {
        diagnostics->clear();
        particles::ParticleEffectCodec::validate(document, *diagnostics);
        for (particles::Diagnostic& d : particles::ParticleEffectLibrary::fallbackDiagnostics(std::string(), document)) diagnostics->push_back(std::move(d));
    }
    return true;
}

Json ParticleEffectEdit::diff(const Json& before, const Json& after) {
    if (!before.is_object() || !after.is_object()) return after;
    Json patch = Json::object();
    for (auto it = before.begin(); it != before.end(); ++it) {
        if (!after.contains(it.key())) patch[it.key()] = nullptr;
    }
    for (auto it = after.begin(); it != after.end(); ++it) {
        if (!before.contains(it.key())) {
            patch[it.key()] = *it;
        } else if (before[it.key()] != *it) {
            // objects merge key by key, anything else is replaced whole
            patch[it.key()] = (it->is_object() && before[it.key()].is_object()) ? diff(before[it.key()], *it) : *it;
        }
    }
    return patch;
}

particles::ParticleTextureFilter ParticleEffectEdit::textureFilterOf(const Project& project, const std::string& texture) {
    if (texture.empty()) return particles::ParticleTextureFilter::Default;
    const fs::path absolute = project.getAssetsPath() / fs::path(texture);
    std::error_code ec;
    if (!fs::is_regular_file(absolute, ec)) return particles::ParticleTextureFilter::Default;
    TextureImportSettings settings;
    TextureImportSettings::load(absolute.string(), settings);
    // a texture without a Filter Mode of its own samples as the project's default: Default says that
    if (!settings.filterMode && !settings.pixelArt) return particles::ParticleTextureFilter::Default;
    switch (settings.resolvedFilterMode(project.getDefaultFilterMode())) {
        case TextureFilterMode::Point: return particles::ParticleTextureFilter::Point;
        case TextureFilterMode::Trilinear: return particles::ParticleTextureFilter::Trilinear;
        case TextureFilterMode::Bilinear: default: return particles::ParticleTextureFilter::Bilinear;
    }
}

namespace {

    // the edit, then the import Filter Mode of a texture it assigned (unless it set the Filter Mode too)
    ParticleEffectEdit::Edit withTextureFilter(const Project* project, const ParticleEffectEdit::Edit& edit) {
        return [project, &edit](particles::ParticleEffectDocument& document) {
            const std::string texture = document.renderer.texture;
            const particles::ParticleTextureFilter filter = document.renderer.textureFilter;
            if (!edit(document)) return false;
            if (document.renderer.texture != texture && document.renderer.textureFilter == filter)
                document.renderer.textureFilter = ParticleEffectEdit::textureFilterOf(*project, document.renderer.texture);
            return true;
        };
    }

}

Command* ParticleEffectEdit::build(Project* project, uint32_t sceneId, const std::vector<Entity>& entities, const Edit& userEdit) {
    const Edit edit = withTextureFilter(project, userEdit);
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject || !sceneProject->scene) return nullptr;
    Scene* scene = sceneProject->scene;

    auto multi = std::make_unique<MultiPropertyCmd>();
    std::map<std::string, bool> assetsDone;
    for (Entity entity : entities) {
        ParticleSystemComponent* particles = scene->findComponent<ParticleSystemComponent>(entity);
        if (!particles) continue;
        if (!particles->effect.empty()) {
            const std::string& path = particles->effect.path;
            if (assetsDone[path]) continue;
            assetsDone[path] = true;
            particles::ParticleEffectDocument document;
            if (!readAsset(path, document)) continue;
            const std::string before = particles::ParticleEffectCodec::write(document);
            if (!edit(document)) continue;
            const std::string after = particles::ParticleEffectCodec::write(document);
            if (after == before) continue;
            multi->addCommand(std::make_unique<ParticleEffectAssetCmd>(project, path, before, after));
        } else {
            particles::ParticleEffectDocument document;
            if (!read(scene, entity, document)) continue;
            const std::string before = particles::ParticleEffectCodec::write(document);
            if (!edit(document)) continue;
            if (particles::ParticleEffectCodec::write(document) == before) continue;
            multi->addPropertyCmd<particles::ParticleEffectDocument>(project, sceneId, entity, ComponentType::ParticleSystemComponent, "inlineEffect", document);
        }
    }
    if (multi->empty()) return nullptr;
    return multi.release();
}

Command* ParticleEffectEdit::buildAsset(Project* project, const std::string& assetPath, const Edit& userEdit) {
    const Edit edit = withTextureFilter(project, userEdit);
    particles::ParticleEffectDocument document;
    if (!readAsset(assetPath, document)) return nullptr;
    const std::string before = particles::ParticleEffectCodec::write(document);
    if (!edit(document)) return nullptr;
    const std::string after = particles::ParticleEffectCodec::write(document);
    if (after == before) return nullptr;
    return new ParticleEffectAssetCmd(project, assetPath, before, after);
}

Command* ParticleEffectEdit::buildSaveAsAsset(Project* project, uint32_t sceneId, const std::vector<Entity>& entities, const std::string& assetPath) {
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject || !sceneProject->scene || entities.empty()) return nullptr;
    particles::ParticleEffectDocument document;
    if (!read(sceneProject->scene, entities.front(), document)) return nullptr;

    const Guid guid = Guid::parse(AssetDatabase::generateGuid());
    auto multi = std::make_unique<MultiPropertyCmd>();
    multi->addCommand(std::make_unique<ParticleEffectAssetCmd>(project, assetPath, std::string(), particles::ParticleEffectCodec::write(document), guid));
    AssetRef ref;
    ref.set(assetPath, guid);
    for (Entity entity : entities) {
        if (!sceneProject->scene->findComponent<ParticleSystemComponent>(entity)) continue;
        multi->addPropertyCmd<AssetRef>(project, sceneId, entity, ComponentType::ParticleSystemComponent, "effect", ref);
    }
    return multi.release();
}

Command* ParticleEffectEdit::buildMakeInline(Project* project, uint32_t sceneId, const std::vector<Entity>& entities) {
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject || !sceneProject->scene) return nullptr;
    auto multi = std::make_unique<MultiPropertyCmd>();
    for (Entity entity : entities) {
        ParticleSystemComponent* particles = sceneProject->scene->findComponent<ParticleSystemComponent>(entity);
        if (!particles || particles->effect.empty()) continue;
        particles::ParticleEffectDocument document;
        if (!readAsset(particles->effect.path, document)) continue;
        multi->addPropertyCmd<particles::ParticleEffectDocument>(project, sceneId, entity, ComponentType::ParticleSystemComponent, "inlineEffect", document);
        multi->addPropertyCmd<AssetRef>(project, sceneId, entity, ComponentType::ParticleSystemComponent, "effect", AssetRef());
    }
    if (multi->empty()) return nullptr;
    return multi.release();
}

std::string ParticleEffectEdit::freeAssetPath(Project* project, const std::string& directory, const std::string& name) {
    std::string base;
    for (char c : name) {
        // a file name every platform takes
        const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' ';
        base += keep ? c : '_';
    }
    if (base.empty()) base = "Particle Effect";
    const std::string prefix = directory.empty() ? std::string() : directory + "/";
    std::string candidate = prefix + base + ".particles";
    for (int i = 1; fs::exists(project->resolveAssetPath(candidate)); i++) {
        candidate = prefix + base + " " + std::to_string(i) + ".particles";
    }
    return candidate;
}
