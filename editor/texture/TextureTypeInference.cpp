// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TextureTypeInference.h"

#include "Catalog.h"
#include "Project.h"
#include "asset/AssetIndex.h"
#include "asset/AssetFileWrite.h"
#include "shader/ShaderManifest.h"
#include "util/Util.h"

#include "json.hpp"
#include "yaml-cpp/yaml.h"
#include "stb_image.h"

#include <algorithm>
#include <cctype>
#include <regex>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    bool endsWith(const std::string& text, const std::string& suffix){
        return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    std::string lowerExtensionOf(const std::string& path){
        std::string extension = fs::path(path).extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c){ return (char)std::tolower(c); });
        return extension;
    }

    // the part of a field locator after the scope: "MeshComponent.submeshes[0].material.normalTexture"
    std::string fieldOf(const DepEdge& edge){
        const FieldLocatorParts parts = parseFieldLocator(edge.field);
        if (!parts.component.empty())
            return parts.component + "." + parts.field;
        return parts.field.empty() ? edge.field : parts.field;
    }

    std::string describe(const DepEdge& edge, const Project& project){
        std::string where = fieldOf(edge);
        const std::string referrer = project.getAssetIndex().referrerPath(edge.referrer);
        if (!referrer.empty())
            where += " of " + referrer;
        return where;
    }

    // a referrer file as the inference reads it: the component names of every entity of a scene or
    // prefab, by its file entity id, and their component nodes (a material's shader value)
    struct ReferrerFile {
        YAML::Node root;
        std::map<uint64_t, std::set<std::string>> components;
        std::map<uint64_t, YAML::Node> componentNodes;
    };

    ReferrerFile readReferrerFile(const fs::path& path){
        ReferrerFile out;
        try{
            out.root = YAML::LoadFile(path.string());
            std::function<void(const YAML::Node&)> visit = [&](const YAML::Node& entities){
                if (!entities || !entities.IsSequence())
                    return;
                for (const YAML::Node& entity : entities){
                    if (!entity.IsMap() || !entity["entity"])
                        continue;
                    const uint64_t id = entity["entity"].as<uint64_t>(0);
                    if (const YAML::Node components = entity["components"]){
                        out.componentNodes.emplace(id, components);
                        for (const auto& component : components){
                            out.components[id].insert(component.first.as<std::string>());
                            // T1 R77: a terrain a game edits keeps its blend maps readable
                            const YAML::Node allow = component.second.IsMap() ? component.second["allowRuntimeEdits"] : YAML::Node();
                            if (allow && allow.IsScalar() && allow.as<bool>(false))
                                out.components[id].insert(TextureTypeInference::TERRAIN_RUNTIME_EDITS_MARK);
                        }
                    }
                    visit(entity["children"]);
                    visit(entity["entities"]);
                }
            };
            if (out.root.IsMap())
                visit(out.root["entities"]);
        }catch (const std::exception&){
            // (a fresh one: assigning a YAML::Node writes through to the node it holds)
            return ReferrerFile();
        }
        return out;
    }

    // the scalar at a locator path below a node ("submeshes[0].material.shader"); "" when absent
    std::string scalarAtPath(const YAML::Node& node, const std::string& path){
        if (!node || !node.IsDefined())
            return std::string();
        if (path.empty())
            return node.IsScalar() ? node.as<std::string>() : std::string();
        const size_t end = path.find_first_of(".[");
        if (end == 0 && path[0] == '['){
            const size_t close = path.find(']');
            if (close == std::string::npos || !node.IsSequence())
                return std::string();
            const std::string digits = path.substr(1, close - 1);
            if (digits.empty() || digits.size() > 9 || digits.find_first_not_of("0123456789") != std::string::npos)
                return std::string();
            const size_t index = (size_t)std::stoull(digits);
            if (index >= node.size())
                return std::string();
            std::string rest = path.substr(close + 1);
            if (!rest.empty() && rest[0] == '.')
                rest.erase(0, 1);
            return scalarAtPath(node[index], rest);
        }
        if (!node.IsMap())
            return std::string();
        const std::string key = path.substr(0, end);
        std::string rest = end == std::string::npos ? std::string() : path.substr(end);
        if (!rest.empty() && rest[0] == '.')
            rest.erase(0, 1);
        return scalarAtPath(node[key], rest);
    }

    // "<what>: <where>[ (lookup: ...)]", what inferredSettings writes: the reference it names
    std::string referenceOfReason(const std::string& reason){
        const size_t colon = reason.find(": ");
        if (colon == std::string::npos)
            return std::string();
        std::string where = reason.substr(colon + 2);
        const size_t lookup = where.rfind(" (lookup: ");
        if (lookup != std::string::npos && !where.empty() && where.back() == ')')
            where.erase(lookup);
        return where;
    }

    // the slots a glTF's materials use an image in (its normalTexture, occlusionTexture...)
    std::vector<TextureSlot> gltfSlots(const fs::path& gltf, const std::string& imageRelativeToModel){
        std::vector<TextureSlot> slots;
        std::string text;
        if (lowerExtensionOf(gltf.string()) != ".gltf" || !assetio::readFile(gltf, text))
            return slots;
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
            return slots;
        const std::string wanted = fs::path(imageRelativeToModel).lexically_normal().generic_string();
        std::set<int> images;
        if (document.contains("images") && document["images"].is_array()){
            for (size_t i = 0; i < document["images"].size(); i++){
                const nlohmann::json& image = document["images"][i];
                if (image.is_object() && image.contains("uri") && image["uri"].is_string() &&
                    fs::path(image["uri"].get<std::string>()).lexically_normal().generic_string() == wanted)
                    images.insert((int)i);
            }
        }
        std::set<int> textures;
        if (document.contains("textures") && document["textures"].is_array()){
            for (size_t t = 0; t < document["textures"].size(); t++){
                const nlohmann::json& texture = document["textures"][t];
                if (texture.is_object() && texture.contains("source") && texture["source"].is_number_integer() &&
                    images.count(texture["source"].get<int>()))
                    textures.insert((int)t);
            }
        }
        if (!document.contains("materials") || !document["materials"].is_array())
            return slots;
        auto uses = [&](const nlohmann::json& material, const char* slot, const char* within = nullptr){
            const nlohmann::json* scope = &material;
            if (within){
                if (!material.contains(within) || !material[within].is_object())
                    return false;
                scope = &material[within];
            }
            return scope->contains(slot) && (*scope)[slot].is_object() && (*scope)[slot].contains("index") &&
                   (*scope)[slot]["index"].is_number_integer() && textures.count((*scope)[slot]["index"].get<int>()) > 0;
        };
        for (const nlohmann::json& material : document["materials"]){
            if (!material.is_object())
                continue;
            if (uses(material, "normalTexture")) slots.push_back(TextureSlot::Normal);
            if (uses(material, "occlusionTexture")) slots.push_back(TextureSlot::Occlusion);
            if (uses(material, "metallicRoughnessTexture", "pbrMetallicRoughness")) slots.push_back(TextureSlot::LinearData);
            if (uses(material, "baseColorTexture", "pbrMetallicRoughness") || uses(material, "emissiveTexture"))
                slots.push_back(TextureSlot::Color);
        }
        return slots;
    }

}

const char* TextureTypeInference::slotName(TextureSlot slot){
    switch (slot){
        case TextureSlot::Normal: return "normal";
        case TextureSlot::Occlusion: return "occlusion";
        case TextureSlot::LinearData: return "linear data";
        case TextureSlot::Sprite: return "sprite";
        case TextureSlot::UI: return "ui";
        case TextureSlot::CpuReadable: return "CPU-read";
        case TextureSlot::Cube: return "cubemap";
        case TextureSlot::SourceFile: return "source file";
        case TextureSlot::Lookup: return "lookup";
        case TextureSlot::CubeFace: return "cube face";
        case TextureSlot::Color: default: return "colour";
    }
}

std::vector<TextureSlot> TextureTypeInference::classify(const DepEdge& edge, const EdgeContext& context){
    std::vector<TextureSlot> slots;
    const std::string field = fieldOf(edge);
    const FieldLocatorParts parts = parseFieldLocator(edge.field);

    if (edge.kind == DepEdgeKind::UIImage){
        // HTML src / CSS url(): RmlUi reads the file's pixels itself
        slots.push_back(TextureSlot::UI);
        slots.push_back(TextureSlot::SourceFile);
        return slots;
    }
    if (edge.kind == DepEdgeKind::TitleArtOutput){
        // the .titleart makes this PNG (S80 Outputs): no use of it. What shows the bake shows the
        // title (referenceEdges brings those references along)
        return slots;
    }
    if (edge.kind == DepEdgeKind::Other && context.referrerPath && lowerExtensionOf(context.referrerPath(edge.referrer)) == ".tileset"){
        // a tileset's image (S50): its tiles draw as sprites do, so it imports as a sprite sheet
        // does (no mips; point filtering in Pixel Art Mode)
        slots.push_back(TextureSlot::Sprite);
        return slots;
    }
    if (edge.kind == DepEdgeKind::ModelUri){
        // a glTF's external image, by the slots of the materials that sample it: the model loader
        // takes its cook by path (MeshSystem), so the source need not ship
        if (context.modelSlots){
            const std::vector<TextureSlot> model = context.modelSlots(edge);
            slots.insert(slots.end(), model.begin(), model.end());
        }
        if (slots.empty())
            slots.push_back(TextureSlot::Color);
        return slots;
    }

    // manifest textures: what the shader's @texture line says of the uniform. A scene's or a
    // material's reference names it "shaderTextures.u_x" (AssetRefSchema's map rows); the schema's
    // row pattern "shaderTextures{u_x}"
    static const std::regex shaderTexture(R"(shaderTextures(?:\{([^}]+)\}|\.([^.\[\]{}]+))$)");
    std::smatch match;
    if (std::regex_search(field, match, shaderTexture)){
        if (context.shaderTextureKind)
            slots = context.shaderTextureKind(edge, match[1].matched ? match[1].str() : match[2].str());
        if (slots.empty())
            slots.push_back(TextureSlot::Color);
        return slots;
    }

    if (endsWith(field, "normalTexture")){
        slots.push_back(TextureSlot::Normal);
    }else if (endsWith(field, "occlusionTexture")){
        slots.push_back(TextureSlot::Occlusion);
    }else if (endsWith(field, "metallicRoughnessTexture") || endsWith(field, "roughnessTexture") ||
               endsWith(field, "metallicTexture") || endsWith(field, "heightTexture")){
        slots.push_back(TextureSlot::LinearData);
    }else if (parts.component == "UIComponent" || parts.component == "ButtonComponent" || parts.component == "ImageComponent"){
        slots.push_back(TextureSlot::UI);
    }else if (parts.component == "PointsComponent"){
        slots.push_back(TextureSlot::Sprite);
    }else if (parts.component == "TerrainComponent" && (parts.field == "heightMap" || parts.field == "holeMap" || endsWith(parts.field, "densityMap"))){
        slots.push_back(TextureSlot::LinearData);
        slots.push_back(TextureSlot::CpuReadable);
    }else if (parts.component == "TerrainComponent" && parts.field.rfind("blendMap", 0) == 0){
        // splat weights: data, filtered per channel; a terrain a game paints reads them on the CPU
        // (T1 R77, R85)
        slots.push_back(TextureSlot::LinearData);
        if (parts.hasEntity && context.componentsOf && context.componentsOf(edge.referrer, parts.entity).count(TextureTypeInference::TERRAIN_RUNTIME_EDITS_MARK))
            slots.push_back(TextureSlot::CpuReadable);
    }else if (parts.component == "LightComponent" && parts.field == "spotMask"){
        slots.push_back(TextureSlot::CpuReadable);
    }else if (field == "postProcessing.lutTexture" || endsWith(field, "lutTexture")){
        slots.push_back(TextureSlot::CpuReadable);
    }else{
        slots.push_back(TextureSlot::Color);
    }

    // terrain surface layers are read from their source file to build the detail array
    if (parts.component == "TerrainComponent" && parts.field.find("surfaceLayers") == 0)
        slots.push_back(TextureSlot::SourceFile);

    // the image a sprite, tilemap or particle entity draws: its Mesh's base colour. Its other
    // textures (a shader's noise or mask, an emissive map) are what their slots say (#1127)
    if (parts.component == "MeshComponent" && parts.hasEntity && context.componentsOf && endsWith(parts.field, "material.baseColorTexture")){
        const std::set<std::string> components = context.componentsOf(edge.referrer, parts.entity);
        static const std::string sprite = Catalog::getComponentName(ComponentType::SpriteComponent, true);
        static const std::string tilemap = Catalog::getComponentName(ComponentType::TilemapComponent, true);
        static const std::string particles = Catalog::getComponentName(ComponentType::ParticleSystemComponent, true);
        if (components.count(sprite) || components.count(tilemap) || components.count(particles))
            slots.push_back(TextureSlot::Sprite);
    }
    return slots;
}

std::vector<TextureSlot> TextureTypeInference::manifestTextureSlots(const ShaderManifestTexture& texture){
    std::vector<TextureSlot> slots;
    if (texture.defaultTexture == ShaderTextureDefault::NORMAL)
        slots.push_back(TextureSlot::Normal);
    // a Pixel FX ramp strip (S48 R9): exact texels, as a sprite's (Nearest, no mips, never compressed)
    else if (texture.defaultTexture == ShaderTextureDefault::RAMP_GREY)
        slots.push_back(TextureSlot::Sprite);
    // `linear`: data the shader reads as numbers (sRGB off)
    else if (texture.linear)
        slots.push_back(TextureSlot::LinearData);
    else
        slots.push_back(TextureSlot::Color);
    if (texture.cube)
        slots.push_back(TextureSlot::Cube);
    if (texture.lookup)
        slots.push_back(TextureSlot::Lookup);
    return slots;
}

TextureInference TextureTypeInference::fromUses(const std::vector<TextureReferenceUse>& uses, const std::string& fileName){
    TextureInference out;
    out.uses = uses;
    const std::string extension = lowerExtensionOf(fileName);
    const TextureReferenceUse* normal = nullptr;
    const TextureReferenceUse* sprite = nullptr;
    const TextureReferenceUse* ui = nullptr;
    const TextureReferenceUse* occlusion = nullptr;
    const TextureReferenceUse* linear = nullptr;
    const TextureReferenceUse* lookup = nullptr;
    std::set<std::string> sourceReaders;
    for (const TextureReferenceUse& use : uses){
        switch (use.slot){
            case TextureSlot::Normal: if (!normal) normal = &use; break;
            case TextureSlot::Sprite: if (!sprite) sprite = &use; break;
            case TextureSlot::UI: if (!ui) ui = &use; break;
            case TextureSlot::Occlusion: if (!occlusion) occlusion = &use; break;
            case TextureSlot::LinearData: if (!linear) linear = &use; break;
            case TextureSlot::Cube: out.shape = TextureShape::Cube; break;
            case TextureSlot::Lookup: if (!lookup) lookup = &use; break;
            case TextureSlot::SourceFile: sourceReaders.insert(use.where); break;
            case TextureSlot::CpuReadable:
                if (!out.cpuReadable){
                    out.cpuReadable = true;
                    out.cpuReason = use.where;
                }
                break;
            case TextureSlot::CubeFace:
                if (!out.cpuCopy){
                    out.cpuCopy = true;
                    out.cpuCopyReason = "face of the six-file cube " + use.where;
                }
                break;
            case TextureSlot::Color: default: break;
        }
    }
    out.readsSource = !sourceReaders.empty();
    // every reference reads the source file itself: the export keeps it and cooks nothing
    out.sourceOnly = !uses.empty() && std::all_of(uses.begin(), uses.end(), [&](const TextureReferenceUse& use){
        return sourceReaders.count(use.where) > 0;
    });

    if (extension == ".hdr" || extension == ".exr"){
        out.type = TextureImportType::HDR;
        out.reason = extension + " source";
        out.linear = true;
    }else if (normal){
        out.type = TextureImportType::Normal;
        out.reason = "normal slot: " + normal->where;
        out.linear = true;
    }else if (sprite){
        out.type = TextureImportType::Sprite;
        out.reason = "sprite: " + sprite->where;
    }else if (ui){
        out.type = TextureImportType::UI;
        out.reason = "UI image: " + ui->where;
    }else if (occlusion){
        out.type = TextureImportType::SingleChannel;
        out.reason = "occlusion slot: " + occlusion->where;
        out.linear = true;
    }else{
        out.type = TextureImportType::Default;
        out.reason = uses.empty() ? "no references" : "colour: " + uses.front().where;
        if (linear){
            out.linear = true;
            out.reason = "linear data slot: " + linear->where;
        }
    }
    // a shader reads the texels exactly: whatever the type, nothing may blend or drop them
    if (lookup){
        out.lookup = true;
        out.reason += " (lookup: " + lookup->where + ")";
    }
    return out;
}

TextureImportSettings TextureTypeInference::inferredSettings(const TextureInference& inference){
    TextureImportSettings settings;
    settings.type = inference.type;
    settings.inferredFrom = inference.reason;
    if (inference.linear && TextureImportSettings::defaultSrgb(inference.type))
        settings.srgb = false;
    if (inference.shape == TextureShape::Cube)
        settings.shape = TextureShape::Cube;
    if (inference.lookup){
        settings.quality = TextureCookQuality::None;
        settings.mipmaps = false;
        settings.streamable = false;
    }
    return settings;
}

bool TextureTypeInference::hasEvidence(const TextureInference& inference){
    return !inference.uses.empty();
}

bool TextureTypeInference::isProvisional(const TextureImportSettings& stored){
    const TextureImportSettings unreferenced = inferredSettings(fromUses({}, "unreferenced.png"));
    return YAML::Dump(stored.serialize()) == YAML::Dump(unreferenced.serialize());
}

bool TextureTypeInference::isSuperseded(const TextureImportSettings& stored, const TextureInference& current, const std::string& fileName){
    if (!stored.type || stored.inferredFrom.empty())
        return false;
    // untouched: exactly what inferredSettings writes for its type and reason, no key an edit adds
    TextureImportSettings untouched;
    untouched.type = stored.type;
    untouched.inferredFrom = stored.inferredFrom;
    if (stored.srgb == std::optional<bool>(false))
        untouched.srgb = false;
    if (stored.shape == std::optional<TextureShape>(TextureShape::Cube))
        untouched.shape = TextureShape::Cube;
    if (stored.quality == std::optional<TextureCookQuality>(TextureCookQuality::None) && stored.mipmaps == std::optional<bool>(false) &&
            stored.streamable == std::optional<bool>(false)){
        untouched.quality = TextureCookQuality::None;
        untouched.mipmaps = false;
        untouched.streamable = false;
    }
    if (YAML::Dump(stored.serialize()) != YAML::Dump(untouched.serialize()))
        return false;
    // the reference its reason names, read again by the current rule: that one alone decides, so
    // another reference neither re-infers it (R2) nor makes two opens disagree
    const std::string where = referenceOfReason(stored.inferredFrom);
    if (where.empty())
        return false;
    std::vector<TextureReferenceUse> named;
    for (const TextureReferenceUse& use : current.uses)
        if (use.where == where)
            named.push_back(use);
    if (named.empty())
        return false;
    const TextureImportSettings now = inferredSettings(fromUses(named, fileName));
    return now.type != stored.type || now.srgb != stored.srgb;
}

std::vector<DepEdge> TextureTypeInference::referenceEdges(Project& project, const std::string& projectRelative){
    const AssetDatabase::Resolution resolution = project.getAssetDatabase().lookupPath(projectRelative);
    const AssetIndex& index = project.getAssetIndex();
    std::vector<DepEdge> edges = index.referencesTo(resolution.found() ? resolution.guid : Guid(), projectRelative, false, 4096);
    // a title's bake is drawn, through its cook, by whatever shows the title: a Title Art Renderer
    // of a scene or prefab, a .vfx layer (S81 R7; a script cannot set a title, R67). Their edges
    // into the .titleart stand for uses of this PNG (fromEdges).
    const size_t direct = edges.size();
    for (size_t i = 0; i < direct; i++){
        if (edges[i].kind != DepEdgeKind::TitleArtOutput)
            continue;
        for (DepEdge& shown : index.referencesTo(edges[i].referrer, index.referrerPath(edges[i].referrer), false, 64))
            edges.push_back(std::move(shown));
    }
    return edges;
}

TextureInference TextureTypeInference::infer(Project& project, const std::string& projectRelative){
    return fromEdges(project, projectRelative, referenceEdges(project, projectRelative));
}

TextureInference TextureTypeInference::fromEdges(const Project& project, const std::string& projectRelative, const std::vector<DepEdge>& edges){
    const AssetIndex& index = project.getAssetIndex();

    std::map<Guid, ReferrerFile> fileCache;
    auto referrerFile = [&](const Guid& referrer) -> const ReferrerFile& {
        auto it = fileCache.find(referrer);
        if (it == fileCache.end()){
            const std::string path = index.referrerPath(referrer);
            it = fileCache.emplace(referrer, path.empty() ? ReferrerFile() : readReferrerFile(project.getProjectPath() / path)).first;
        }
        return it->second;
    };
    EdgeContext context;
    context.componentsOf = [&](const Guid& referrer, uint64_t entity) -> std::set<std::string> {
        const ReferrerFile& file = referrerFile(referrer);
        auto found = file.components.find(entity);
        return found == file.components.end() ? std::set<std::string>() : found->second;
    };
    context.shaderTextureKind = [&](const DepEdge& edge, const std::string& uniform) -> std::vector<TextureSlot> {
        auto slotsOf = [&](const std::shared_ptr<const ShaderManifest>& manifest) -> std::vector<TextureSlot> {
            if (manifest){
                for (const ShaderManifestTexture& texture : manifest->textures)
                    if (texture.uniform == uniform)
                        return manifestTextureSlots(texture);
            }
            return {};
        };
        // the shader of the same material or component, as its value names it (the reference the
        // manifest registry takes: a library shader, a fork's base, "vert|frag" or a .frag)
        const std::string prefix = edge.field.substr(0, edge.field.rfind("shaderTextures"));
        const ReferrerFile& file = referrerFile(edge.referrer);
        std::string shader;
        for (const char* key : {"shader", "customShader"}){
            const FieldLocatorParts parts = parseFieldLocator(prefix + key);
            if (parts.hasEntity && !parts.component.empty()){
                auto components = file.componentNodes.find(parts.entity);
                std::string component;
                try{
                    component = Catalog::getComponentName(Catalog::getComponentType(parts.component), true);
                }catch (const std::exception&){
                    component.clear();
                }
                if (components != file.componentNodes.end() && !component.empty())
                    shader = scalarAtPath(components->second[component], parts.field);
            }else if (parts.scope == "material"){
                // a .material file: the material is the document
                shader = scalarAtPath(file.root, parts.field);
            }
            if (!shader.empty())
                break;
        }
        // else its two file edges (a value the index read before the file changed): one reference
        // of the pair, never a lone .vert, which no manifest is named by
        if (shader.empty()){
            std::string vert, frag;
            for (const DepEdge& sibling : index.fileEdgesOf(edge.referrer)){
                if (sibling.kind != DepEdgeKind::MaterialShader && sibling.field != prefix + "customShader" && sibling.field != prefix + "shader")
                    continue;
                if (sibling.field.compare(0, prefix.size(), prefix) != 0)
                    continue;
                const std::string extension = lowerExtensionOf(sibling.targetPath);
                if (extension == ".vert" && vert.empty())
                    vert = sibling.targetPath;
                else if (extension == ".frag" && frag.empty())
                    frag = sibling.targetPath;
            }
            shader = !vert.empty() && !frag.empty() ? Util::makeCustomShader(vert, frag) : frag;
        }
        if (!shader.empty()){
            const std::vector<TextureSlot> slots = slotsOf(ShaderManifests::get(shader));
            if (!slots.empty())
                return slots;
        }
        return {TextureSlot::Color};
    };
    context.referrerPath = [&](const Guid& referrer){ return index.referrerPath(referrer); };
    context.modelSlots = [&](const DepEdge& edge) -> std::vector<TextureSlot> {
        const std::string model = index.referrerPath(edge.referrer);
        if (model.empty())
            return {};
        const fs::path modelPath = project.getProjectPath() / model;
        const fs::path relative = (project.getProjectPath() / projectRelative).lexically_relative(modelPath.parent_path());
        return gltfSlots(modelPath, relative.generic_string());
    };

    std::vector<TextureReferenceUse> uses;
    // a cube face of six files is a 2D texture; one file in a cube slot is a cross
    for (const DepEdge& edge : edges){
        // an edge into the title that bakes this PNG (referenceEdges): it shows the bake
        if (lowerExtensionOf(edge.targetPath) == ".titleart"){
            uses.push_back({TextureSlot::Color, describe(edge, project) + " (shows " + edge.targetPath + ")"});
            continue;
        }
        for (TextureSlot slot : classify(edge, context))
            uses.push_back({slot, describe(edge, project)});
        const FieldLocatorParts parts = parseFieldLocator(edge.field);
        if ((parts.component == "SkyboxComponent" || parts.component == "ReflectionProbeComponent") && parts.field == "texture"){
            // the other faces of this field point elsewhere: count every edge of the referrer's field
            int faces = 0;
            for (const DepEdge& sibling : index.fileEdgesOf(edge.referrer))
                faces += sibling.field == edge.field ? 1 : 0;
            // a face of six files is a 2D texture whose pixels IBL reads on the CPU
            uses.push_back({faces <= 1 ? TextureSlot::Cube : TextureSlot::CubeFace, describe(edge, project)});
        }
    }
    // a cube slot's file is a cross (4:3 or 3:4); anything else is a face of six files (an edit
    // the index has not seen yet, an unsaved scene): a 2D texture IBL reads
    const bool cube = std::any_of(uses.begin(), uses.end(), [](const TextureReferenceUse& use){ return use.slot == TextureSlot::Cube; });
    int width = 0, height = 0, channels = 0;
    // (the ratio test of TextureData::splitCubeMapCross)
    if (cube && stbi_info((project.getProjectPath() / projectRelative).string().c_str(), &width, &height, &channels) && height > 0 &&
            (uint64_t)width * 100 / (uint64_t)height != 133 && (uint64_t)width * 100 / (uint64_t)height != 75){
        for (TextureReferenceUse& use : uses)
            if (use.slot == TextureSlot::Cube)
                use.slot = TextureSlot::CubeFace;
    }
    return fromUses(uses, projectRelative);
}

std::vector<std::string> TextureTypeInference::conflicts(TextureImportType type, const TextureInference& references){
    // one line per kind of conflict, not per reference (a texture forty materials bind is one
    // decision): its first reference, how many more, and the type that ends it
    struct Kind {
        std::string what;       // "a normal slot binds this default texture"
        std::string fix;        // "" when no type ends it
        std::string first;
        size_t count = 0;
    };
    std::vector<Kind> kinds;
    auto add = [&](const std::string& what, const std::string& fix, const std::string& where){
        for (Kind& kind : kinds){
            if (kind.what == what){
                kind.count++;
                return;
            }
        }
        kinds.push_back({what, fix, where, 1});
    };
    for (const TextureReferenceUse& use : references.uses){
        const bool colourSlot = use.slot == TextureSlot::Color;
        if (type == TextureImportType::Normal && colourSlot)
            add("a colour slot binds this normal map", "default", use.where);
        else if (type != TextureImportType::Normal && use.slot == TextureSlot::Normal)
            add(std::string("a normal slot binds this ") + textureImportTypeName(type) + " texture", "normal", use.where);
        else if (type == TextureImportType::SingleChannel && (colourSlot || use.slot == TextureSlot::Sprite || use.slot == TextureSlot::UI))
            add("a colour slot binds this single-channel texture", "default", use.where);
        else if (type == TextureImportType::HDR && (use.slot == TextureSlot::UI || use.slot == TextureSlot::Sprite))
            add("an HDR texture is used as a sprite or UI image", "", use.where);
    }
    std::vector<std::string> out;
    for (const Kind& kind : kinds){
        std::string line = kind.what + ": " + kind.first;
        if (kind.count > 1)
            line += " (and " + std::to_string(kind.count - 1) + " more reference(s))";
        if (!kind.fix.empty())
            line += "; its type " + kind.fix + " ends it, the other import settings stay";
        out.push_back(line);
    }
    return out;
}
