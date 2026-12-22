// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "vfx/VfxEffectAsset.h"

#include "Engine.h"
#include "Log.h"
#include "io/Data.h"
#include "io/FileData.h"
#include "media/VideoFormats.h"
#include "particles/ParticleCompiler.h"
#include "particles/ParticleEffectCodec.h"
#include "particles/ParticleEffectLibrary.h"
#include "particles/ParticleMeshes.h"
#include "pool/TextureDataPool.h"
#include "texture/Texture.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxTitleSource.h"
#include "vfx/VfxVideoSource.h"

#include <cstdio>
#include <map>

using namespace jasperengine;

namespace {

    using VfxaCache = std::map<std::string, std::shared_ptr<vfx::VfxEffectData>>;

    VfxaCache& vfxaCache(){
        static VfxaCache cache;
        return cache;
    }

    vfx::Issue vfxaIssue(bool error, const char* code, const std::string& layer, const std::string& message){
        vfx::Issue issue;
        issue.error = error;
        issue.code = code;
        issue.path = layer.empty() ? std::string() : "layers." + layer;
        issue.message = message;
        issue.layer = layer;
        return issue;
    }

    bool vfxaFileExists(const std::string& path){
        if (path.empty())
            return false;
        FileData* file = FileData::newFile(path.c_str());
        const bool exists = file != nullptr && file->length() > 0;
        delete file;
        return exists;
    }

    // the directory part of an asset path, with its slash ("Effects/" of "Effects/blast.vfx")
    std::string vfxaDirectoryOf(const std::string& path){
        const size_t slash = path.find_last_of("/\\");
        return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
    }

    // the meshes an emitter can read without a GameObject: primitives and model assets (a
    // GameObject source has none: Shape > Mesh then emits from the origin, as the compiler says)
    particles::CompileEnvironment vfxaEmitterEnvironment(){
        particles::CompileEnvironment environment;
        environment.mesh = [](const particles::MeshSource& source, particles::MeshGeometry& out){
            particles::ParticleMeshData data;
            switch (source.type){
                case particles::MeshSourceType::Primitive:
                    particles::ParticleMeshes::primitive(source.primitive, data);
                    break;
                case particles::MeshSourceType::Model:
                    if (!particles::ParticleMeshes::model(source.model, source.submesh, data))
                        return false;
                    break;
                case particles::MeshSourceType::GameObject:
                    return false;
            }
            particles::ParticleMeshes::geometry(data, out);
            return true;
        };
        return environment;
    }

    std::string vfxaDiagnostics(const std::vector<particles::Diagnostic>& diagnostics){
        return particles::ParticleEffectCodec::format(diagnostics);
    }

    // R10: a Particles layer's emitter: the referenced or inline effect, the layer's merge patch,
    // then the role's gradient as its Color over Lifetime (null when it does not compile)
    std::shared_ptr<const particles::CompiledEffect> vfxaCompileEmitter(const vfx::CompiledEffect& compiled, const vfx::CompiledLayer& layer,
                                                                        const Gradient* role, std::vector<vfx::Issue>* issues,
                                                                        uint64_t* version){
        const vfx::CompiledParticles& p = layer.particles;
        particles::ParticleEffectDocument document;
        std::vector<particles::Diagnostic> diagnostics;
        if (p.effectIndex >= 0 && (size_t)p.effectIndex < compiled.assets.size()){
            const std::string& path = compiled.assets[(size_t)p.effectIndex];
            const particles::EffectAsset& asset = particles::ParticleEffectLibrary::get(path);
            if (version)
                *version = asset.version;
            if (!asset.document){
                if (issues)
                    issues->push_back(vfxaIssue(true, "missing_asset", layer.id, "the particle effect " + path + " does not read: the layer draws nothing"));
                return nullptr;
            }
            document = *asset.document;
        }else if (p.inlineEmitter.is_object()){
            if (!particles::ParticleEffectCodec::fromJson(p.inlineEmitter, document, diagnostics)){
                if (issues)
                    issues->push_back(vfxaIssue(true, "bad_emitter", layer.id, "its inline emitter does not read: " + vfxaDiagnostics(diagnostics)));
                return nullptr;
            }
        }else{
            // validate() names a layer with no emitter
            return nullptr;
        }
        if (p.overrides.is_object() && !p.overrides.empty()){
            diagnostics.clear();
            if (!particles::ParticleEffectCodec::applyMergePatch(document, p.overrides, diagnostics) && issues)
                issues->push_back(vfxaIssue(false, "bad_emitter", layer.id, "its overrides do not apply (the emitter plays without them): " + vfxaDiagnostics(diagnostics)));
        }
        if (role){
            // the role's colours; a role without alpha keys (the usual: roles are colour ramps)
            // keeps the emitter's own fade over its life
            particles::ColorOverLifetimeModule& colour = document.colorOverLifetime;
            const bool hadGradient = colour.present && colour.enabled && colour.color.usesGradient();
            Gradient replaced = *role;
            if (replaced.alphaKeys.empty() && hadGradient)
                replaced.alphaKeys = colour.color.gradient.alphaKeys;
            colour.present = true;
            colour.enabled = true;
            colour.color.mode = particles::GradientValueMode::Gradient;
            colour.color.gradient = replaced;
        }
        std::shared_ptr<particles::CompiledEffect> effect = particles::ParticleCompiler::compile(document, vfxaEmitterEnvironment());
        if (!effect || !effect->valid){
            if (issues)
                issues->push_back(vfxaIssue(true, "bad_emitter", layer.id, "its emitter does not compile: " + (effect ? vfxaDiagnostics(effect->diagnostics) : std::string())));
            return nullptr;
        }
        return effect;
    }

    std::shared_ptr<vfx::SurfaceGeometry> vfxaGeometry(const vfx::MeshGeometry& mesh){
        std::vector<vfx::SurfaceVertex> vertices;
        vertices.reserve(mesh.vertices.size());
        for (const vfx::MeshVertex& v : mesh.vertices)
            vertices.push_back({v.position, v.normal, v.uv});
        std::vector<uint32_t> indices(mesh.indices.begin(), mesh.indices.end());
        std::shared_ptr<vfx::SurfaceGeometry> geometry = std::make_shared<vfx::SurfaceGeometry>();
        geometry->set(vertices, indices);
        return geometry;
    }

}

// ---------------------------------------------------------------- names

const char* vfx::builtinPatternName(PatternKind kind){
    switch (kind){
        case PatternKind::Clouds: return "clouds";
        case PatternKind::Flames: return "flames";
        case PatternKind::Cells: return "cells";
        case PatternKind::Sigil: return "sigil";
        case PatternKind::Streaks: return "streaks";
        case PatternKind::Waves: return "waves";
        case PatternKind::Dots: return "dots";
        case PatternKind::None:
        case PatternKind::Texture:
            break;
    }
    return "";
}

std::string vfx::bakeRecipeHash(const VfxDocument& document){
    VfxDocument recipe = document;
    recipe.preview = Preview();
    recipe.hasLibrary = false;
    recipe.library = LibraryInfo();
    const std::string text = VfxCodec::write(recipe);
    uint64_t hash = 1469598103934665603ull;
    for (unsigned char c : text){
        hash ^= (uint64_t)c;
        hash *= 1099511628211ull;
    }
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)hash);
    return hex;
}

std::string vfx::bakeIndexPath(const std::string& vfxPath){
    const std::string extension = kVfxExtension;
    std::string stem = vfxPath;
    if (stem.size() >= extension.size() && stem.compare(stem.size() - extension.size(), extension.size(), extension) == 0)
        stem.resize(stem.size() - extension.size());
    return stem + VFX_BAKE_JSON_SUFFIX;
}

std::shared_ptr<const particles::CompiledEffect> vfx::compileSubEmitter(const particles::SubEmitterEntry& entry){
    const particles::EffectAsset& asset = particles::ParticleEffectLibrary::get(entry.effect);
    if (!asset.document)
        return nullptr;
    particles::CompileEnvironment environment = vfxaEmitterEnvironment();
    environment.inheritsRotation = entry.inheritRotation;
    environment.followsParent = entry.followParent;
    environment.followsRotation = entry.followRotation;
    environment.followsScale = entry.followScale;
    std::shared_ptr<particles::CompiledEffect> child = particles::ParticleCompiler::compile(*asset.document, environment);
    return child && child->valid ? child : nullptr;
}

// ---------------------------------------------------------------- the cache

std::shared_ptr<vfx::VfxEffectAsset> vfx::VfxEffectAsset::acquire(const std::string& path, std::string* error){
    VfxaCache& cache = vfxaCache();
    auto found = cache.find(path);
    if (found != cache.end())
        return found->second;
    std::shared_ptr<VfxEffectData> asset = std::make_shared<VfxEffectData>(path);
    // a file that does not read is not kept: the next acquire tries again
    if (!asset->readFile(error))
        return nullptr;
    cache[path] = asset;
    return asset;
}

std::shared_ptr<vfx::VfxEffectAsset> vfx::VfxEffectAsset::fromDocument(const VfxDocument& document){
    std::shared_ptr<VfxEffectData> asset = std::make_shared<VfxEffectData>(std::string());
    asset->setDocument(document);
    return asset;
}

bool vfx::VfxEffectAsset::reload(const std::string& path){
    VfxaCache& cache = vfxaCache();
    auto found = cache.find(path);
    if (found == cache.end())
        return true;
    std::string error;
    if (!found->second->readFile(&error)){
        Log::error("Visual Effects: %s does not read again (%s): the effect keeps playing as it was", path.c_str(), error.c_str());
        return false;
    }
    return true;
}

void vfx::VfxEffectAsset::collect(bool all){
    VfxaCache& cache = vfxaCache();
    for (auto it = cache.begin(); it != cache.end();){
        if (all)
            it->second->releaseGpu();
        if (all || it->second.use_count() == 1)
            it = cache.erase(it);
        else
            ++it;
    }
    if (all)
        PatternCache::clear();
    else
        PatternCache::releaseUnused();
}

// ---------------------------------------------------------------- VfxEffectData

vfx::VfxEffectData::VfxEffectData(const std::string& path): assetPath(path){
}

vfx::VfxEffectData::~VfxEffectData() = default;

bool vfx::VfxEffectData::readFile(std::string* error){
    Data data;
    if (data.open(assetPath.c_str()) != FileErrors::FILEDATA_OK){
        if (error)
            *error = "cannot read " + assetPath;
        return false;
    }
    VfxDocument next;
    std::vector<Issue> readIssues;
    if (!VfxCodec::read(data.readString(), next, readIssues)){
        if (error){
            *error = assetPath + " is not a Visual Effect";
            for (const Issue& issue : readIssues){
                if (issue.error){
                    *error += ": " + issue.message;
                    break;
                }
            }
        }
        return false;
    }
    apply(next, std::move(readIssues));
    return true;
}

void vfx::VfxEffectData::setDocument(const VfxDocument& document){
    apply(document, std::vector<Issue>());
}

void vfx::VfxEffectData::apply(const VfxDocument& document, std::vector<Issue> readIssues){
    doc = document;
    assetIssues = std::move(readIssues);
    rebuild();
    documentRevision++;
}

void vfx::VfxEffectData::addIssue(bool error, const char* code, const std::string& layer, const std::string& message){
    assetIssues.push_back(vfxaIssue(error, code, layer, message));
}

void vfx::VfxEffectData::rebuild(){
    compile(doc, compiledEffect, assetIssues);
    const std::string name = assetPath.empty() ? std::string("a Visual Effect") : assetPath;

    // the roles as drawn: an exposed gradient's default replaces its role (R8)
    roles.clear();
    for (const CompiledRole& role : compiledEffect.roles)
        roles.push_back(role.gradient);
    buildRampAtlas(compiledEffect, rampAtlas);
    for (const CompiledExposed& exposed : compiledEffect.exposed){
        if (exposed.type != ExposedType::Gradient || !exposed.hasDefaultGradient || exposed.roleIndex < 0)
            continue;
        roles[(size_t)exposed.roleIndex] = exposed.defaultGradient;
        rewriteRampRole(compiledEffect, compiledEffect.roles[(size_t)exposed.roleIndex].name, exposed.defaultGradient, rampAtlas);
    }
    rampGpu.setPixels((int)rampAtlas.rows, rampAtlas.pixels.data());

    if (!card){
        std::vector<SurfaceVertex> vertices;
        std::vector<uint32_t> indices;
        SurfaceGeometry::buildQuad(vertices, indices);
        card = std::make_shared<SurfaceGeometry>();
        card->set(vertices, indices);
    }

    patternEntries.clear();
    shared.clear();
    shared.resize(compiledEffect.layers.size());
    for (size_t i = 0; i < compiledEffect.layers.size(); i++){
        const CompiledLayer& layer = compiledEffect.layers[i];
        VfxLayerShared& s = shared[i];
        if (const Layer* source = doc.layers.find(layer.id))
            s.features = layerFeatures(doc, layer.id, *source);
        switch (layer.type){
            case LayerType::Ribbon:
            case LayerType::Mesh: {
                std::string patternPath;
                if (layer.surface.params.pattern == PatternKind::Texture){
                    if (layer.surface.patternTextureIndex >= 0)
                        patternPath = compiledEffect.assets[(size_t)layer.surface.patternTextureIndex];
                }else if (layer.surface.params.pattern != PatternKind::None){
                    const char* builtin = builtinPatternPath(builtinPatternName(layer.surface.params.pattern));
                    if (builtin) patternPath = builtin;
                }
                if (!patternPath.empty()){
                    for (size_t p = 0; p < patternEntries.size() && s.pattern < 0; p++){
                        if (patternEntries[p].path == patternPath)
                            s.pattern = (int32_t)p;
                    }
                    if (s.pattern < 0){
                        VfxPatternEntry entry;
                        entry.path = patternPath;
                        patternEntries.push_back(std::move(entry));
                        s.pattern = (int32_t)(patternEntries.size() - 1);
                    }
                }
                if (layer.type == LayerType::Ribbon){
                    if (layer.ribbon.stripIndex >= 0){
                        const RibbonStrip& strip = compiledEffect.strips[(size_t)layer.ribbon.stripIndex];
                        s.stripIndices.assign(strip.indices.begin(), strip.indices.end());
                    }
                }else if (layer.mesh.geometryIndex >= 0){
                    s.geometry = vfxaGeometry(compiledEffect.geometries[(size_t)layer.mesh.geometryIndex]);
                }
                break;
            }
            case LayerType::Occluder:
                if (layer.occluder.geometryIndex >= 0)
                    s.geometry = vfxaGeometry(compiledEffect.geometries[(size_t)layer.occluder.geometryIndex]);
                break;
            case LayerType::Media: {
                // the card's uv is (0, 0) at its top left, as an image's rows run
                s.geometry = card;
                const std::string source = layer.media.sourceIndex >= 0 ? compiledEffect.assets[(size_t)layer.media.sourceIndex] : std::string();
                if (source.empty()){
                    s.skipped = true;
                }else if (VideoFormats::isVideoPath(source)){
                    if (VfxVideoSource::isBuilt()){
                        // R20, R49: each instance plays it at its own time through its own source
                        s.video = true;
                    }else{
                        // R38: skipped, and said in one line for the process (the issue names every layer)
                        s.skipped = true;
                        addIssue(false, "module_off", layer.id, "the video " + source + " is not drawn: this player has no video module");
                        static bool videoSaid = false;
                        if (!videoSaid){
                            videoSaid = true;
                            Log::warn("Visual Effects: %s: the Media layer '%s' shows a video, which needs the video module this player leaves out (no "
                                      "video Media layer draws)", name.c_str(), layer.name.c_str());
                        }
                    }
                }else{
                    s.image = std::make_shared<Texture>(source);
                }
                break;
            }
            case LayerType::Lettering:
                s.geometry = card;
                if (!VfxTitleSource::isBuilt()){
                    // R38: skipped, and said in one line for the process (the issue names every layer)
                    s.skipped = true;
                    addIssue(false, "module_off", layer.id, "the Lettering is not drawn: this player has no titleart module");
                    static bool letteringSaid = false;
                    if (!letteringSaid){
                        letteringSaid = true;
                        Log::warn("Visual Effects: %s: the Lettering layer '%s' needs the titleart module, which this player leaves out (no Lettering "
                                  "layer draws)", name.c_str(), layer.name.c_str());
                    }
                }else if (layer.lettering.titleIndex < 0){
                    s.skipped = true;
                }
                break;
            case LayerType::Particles:
                s.emitter = vfxaCompileEmitter(compiledEffect, layer, layer.particles.colorRoleIndex >= 0 ? roleGradient(layer.particles.colorRoleIndex) : nullptr,
                                               &assetIssues, &s.emitterVersion);
                break;
            case LayerType::Screen:
            case LayerType::Overlay:
            case LayerType::Count:
                break;
        }
    }
    particleGeneration = particles::ParticleEffectLibrary::generation();
    preparedFrame = UINT64_MAX;
    loadBake();
}

const Gradient* vfx::VfxEffectData::roleGradient(int32_t roleIndex) const{
    if (roleIndex < 0 || (size_t)roleIndex >= roles.size())
        return nullptr;
    return &roles[(size_t)roleIndex];
}

void vfx::VfxEffectData::prepareDraw(){
    const uint64_t frame = Engine::getFrameIndex();
    if (preparedFrame == frame)
        return;
    preparedFrame = frame;
    const std::string name = assetPath.empty() ? std::string("a Visual Effect") : assetPath;

    for (size_t p = 0; p < patternEntries.size(); p++){
        VfxPatternEntry& entry = patternEntries[p];
        if (entry.state != VfxLoadState::Pending)
            continue;
        if (!entry.texture)
            entry.texture = PatternCache::acquire(entry.path);
        // a pattern another effect already drew has its GPU texture and no pixels (released after
        // the upload): load() would read the file again, and a preview waited on that reload
        if (entry.texture && entry.texture->isReady()){
            entry.state = VfxLoadState::Ready;
            continue;
        }
        const ResourceLoadState state = entry.texture ? entry.texture->load().state : ResourceLoadState::Failed;
        if (state == ResourceLoadState::Finished){
            entry.state = VfxLoadState::Ready;
        }else if (state == ResourceLoadState::Failed){
            // drawn unpatterned from now on (a variant without the fetch), and said once
            entry.state = VfxLoadState::Missing;
            for (size_t i = 0; i < shared.size(); i++){
                if (shared[i].pattern == (int32_t)p){
                    shared[i].features &= ~(uint32_t)(SurfaceFeature_Pattern | SurfaceFeature_Distortion);
                    addIssue(false, "missing_asset", compiledEffect.layers[i].id, "the pattern " + entry.path + " is missing: the layer draws unpatterned");
                }
            }
            Log::warn("Visual Effects: %s: the pattern %s is missing; its layers draw unpatterned", name.c_str(), entry.path.c_str());
        }
    }

    for (size_t i = 0; i < shared.size(); i++){
        VfxLayerShared& s = shared[i];
        const CompiledLayer& layer = compiledEffect.layers[i];
        if (s.skipped)
            continue;
        if (layer.type == LayerType::Media && s.image && s.imageState == VfxLoadState::Pending){
            if (s.image->isReady()){
                s.imageState = VfxLoadState::Ready;
                continue;
            }
            const ResourceLoadState state = s.image->load().state;
            if (state == ResourceLoadState::Finished){
                s.imageState = VfxLoadState::Ready;
            }else if (state == ResourceLoadState::Failed){
                s.imageState = VfxLoadState::Missing;
                s.skipped = true;
                addIssue(false, "missing_asset", layer.id, "the image " + s.image->getPath() + " is missing: the Media layer draws nothing");
                Log::warn("Visual Effects: %s: the Media layer '%s' has no image (%s)", name.c_str(), layer.name.c_str(), s.image->getPath().c_str());
            }
        }
    }
}

void vfx::VfxEffectData::skipLayer(size_t layerIndex, const std::string& message){
    if (layerIndex >= shared.size() || shared[layerIndex].skipped)
        return;
    shared[layerIndex].skipped = true;
    const CompiledLayer& layer = compiledEffect.layers[layerIndex];
    addIssue(false, "missing_asset", layer.id, message);
    const std::string name = assetPath.empty() ? std::string("a Visual Effect") : assetPath;
    Log::warn("Visual Effects: %s: the layer '%s': %s", name.c_str(), layer.name.c_str(), message.c_str());
}

void vfx::VfxEffectData::refreshEmitters(){
    const uint64_t generation = particles::ParticleEffectLibrary::generation();
    if (generation == particleGeneration)
        return;
    particleGeneration = generation;
    for (size_t i = 0; i < shared.size(); i++){
        const CompiledLayer& layer = compiledEffect.layers[i];
        if (layer.type != LayerType::Particles || layer.particles.effectIndex < 0)
            continue;
        const std::string& path = compiledEffect.assets[(size_t)layer.particles.effectIndex];
        if (particles::ParticleEffectLibrary::version(path) == shared[i].emitterVersion)
            continue;
        std::vector<Issue> issues;
        shared[i].emitter = vfxaCompileEmitter(compiledEffect, layer, roleGradient(layer.particles.colorRoleIndex), &issues, &shared[i].emitterVersion);
        for (const Issue& issue : issues)
            Log::error("Visual Effects: %s: %s", layer.name.c_str(), issue.message.c_str());
    }
}

std::shared_ptr<const particles::CompiledEffect> vfx::VfxEffectData::compileEmitter(size_t layerIndex, const Gradient* role) const{
    if (layerIndex >= compiledEffect.layers.size())
        return nullptr;
    const CompiledLayer& layer = compiledEffect.layers[layerIndex];
    if (layer.type != LayerType::Particles)
        return nullptr;
    if (!role)
        return shared[layerIndex].emitter;
    return vfxaCompileEmitter(compiledEffect, layer, role, nullptr, nullptr);
}

void vfx::VfxEffectData::loadBake(){
    baked = BakedSheet();
    bakeCurrent = false;
    bakedImage.reset();
    if (assetPath.empty())
        return;
    const std::string index = bakeIndexPath(assetPath);
    if (!vfxaFileExists(index))
        return;
    std::string error;
    BakedSheet sheet;
    if (!loadBakedSheet(index, sheet, &error)){
        addIssue(false, "stale_bake", "", index + " does not read (" + error + "): the effect plays Live");
        return;
    }
    if (sheet.recipe != bakeRecipeHash(doc)){
        addIssue(false, "stale_bake", "", index + " is older than the effect: bake it again; the effect plays Live until then");
        return;
    }
    baked = std::move(sheet);
    bakeCurrent = !baked.empty();
    if (bakeCurrent)
        bakedImage = std::make_shared<Texture>(vfxaDirectoryOf(index) + baked.image);
}

bool vfx::VfxEffectData::hasCurrentBake() const{
    return bakeCurrent && bakedImage != nullptr;
}

const vfx::BakedSheet* vfx::VfxEffectData::bakedSheet() const{
    return hasCurrentBake() ? &baked : nullptr;
}

Texture* vfx::VfxEffectData::bakedTexture(){
    return hasCurrentBake() ? bakedImage.get() : nullptr;
}

void vfx::VfxEffectData::setBakedSheet(const BakedSheet& sheet, std::shared_ptr<Texture> image){
    baked = sheet;
    bakedImage = std::move(image);
    bakeCurrent = !baked.empty() && bakedImage != nullptr;
}

void vfx::VfxEffectData::releaseGpu(){
    for (VfxLayerShared& s : shared){
        if (s.geometry)
            s.geometry->release();
    }
    if (card)
        card->release();
    rampGpu.release();
}
