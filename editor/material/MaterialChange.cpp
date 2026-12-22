// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "MaterialChange.h"
#include "component/MeshComponent.h"

#include "MaterialPresets.h"
#include "command/type/MultiPropertyCmd.h"
#include "pixelart/PaletteUse.h"
#include "shader/ShaderManifest.h"

#include <type_traits>
#include <utility>
#include <vector>

using namespace jasperengine;

Material editor::applyMaterialPreset(const MaterialPreset& preset, const Material& material, const std::string& meshShader) {
    Material result = material;
    if (preset.apply) preset.apply(result, meshShader);
    // a lighting mode the preset's shader does not list would draw its default anyway: auto
    if (result.shader != material.shader && !result.shader.empty()) {
        std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get(result.shader);
        if (!Catalog::supportsLighting(result.lighting, (manifest && manifest->present) ? manifest.get() : nullptr))
            result.lighting = MaterialLighting::AUTO;
    }
    return result;
}

std::string editor::meshShaderFor(Scene* scene, Entity entity) {
    const MeshComponent* mesh = scene ? scene->findComponent<MeshComponent>(entity) : nullptr;
    if (mesh && !mesh->customShader.empty()) return mesh->customShader;
    return scene ? scene->getDefaultCustomShader(ShaderType::MESH) : std::string();
}

bool editor::addMaterialChangeCommands(MultiPropertyCmd& multi, Project* project, uint32_t sceneId, Entity entity, unsigned int submesh,
                                       const Material& from, const Material& to, const std::function<void()>& onChanged) {
    const std::string prefix = "submeshes[" + std::to_string(submesh) + "].material";
    if (from == to) return false;

    // a UV set or the name has no field path of its own: the whole material then
    if (from.name != to.name || from.baseColorTexCoord != to.baseColorTexCoord ||
            from.metallicRoughnessTexCoord != to.metallicRoughnessTexCoord || from.occlusionTexCoord != to.occlusionTexCoord ||
            from.emissiveTexCoord != to.emissiveTexCoord || from.normalTexCoord != to.normalTexCoord) {
        multi.addPropertyCmd<Material>(project, sceneId, entity, ComponentType::MeshComponent, prefix, to, onChanged);
        return true;
    }

    auto field = [&](const char* name, const auto& before, const auto& after) {
        using T = std::decay_t<decltype(after)>;
        if (before == after) return;
        if constexpr (std::is_enum_v<T>) {
            multi.addPropertyCmd<int>(project, sceneId, entity, ComponentType::MeshComponent, prefix + "." + name, (int)after, onChanged);
        } else {
            multi.addPropertyCmd<T>(project, sceneId, entity, ComponentType::MeshComponent, prefix + "." + name, after, onChanged);
        }
    };
    // the shader first: a property command reloads what the values after it follow
    field("shader", from.shader, to.shader);
    field("shaderParams", from.shaderParams, to.shaderParams);
    field("shaderTextures", from.shaderTextures, to.shaderTextures);
    field("shaderFeatures", from.shaderFeatures, to.shaderFeatures);
    field("shaderGlobalBindings", from.shaderGlobalBindings, to.shaderGlobalBindings);
    field("shaderPalettes", from.shaderPalettes.get(), to.shaderPalettes.get());
    field("baseColorFactor", from.baseColorFactor, to.baseColorFactor);
    field("metallicFactor", from.metallicFactor, to.metallicFactor);
    field("roughnessFactor", from.roughnessFactor, to.roughnessFactor);
    field("alphaCutoff", from.alphaCutoff, to.alphaCutoff);
    field("foliageTransmission", from.foliageTransmission, to.foliageTransmission);
    field("emissiveFactor", from.emissiveFactor, to.emissiveFactor);
    field("alphaMode", from.alphaMode, to.alphaMode);
    field("stochasticTiling", from.stochasticTiling, to.stochasticTiling);
    field("stochasticCellSize", from.stochasticCellSize, to.stochasticCellSize);
    field("stochasticBlendSharpness", from.stochasticBlendSharpness, to.stochasticBlendSharpness);
    field("stochasticContrast", from.stochasticContrast, to.stochasticContrast);
    field("stochasticRotation", from.stochasticRotation, to.stochasticRotation);
    field("uvTransform", from.uvTransform.get(), to.uvTransform.get());
    field("baseColorTexture", from.baseColorTexture, to.baseColorTexture);
    field("emissiveTexture", from.emissiveTexture, to.emissiveTexture);
    field("metallicRoughnessTexture", from.metallicRoughnessTexture, to.metallicRoughnessTexture);
    field("occlusionTexture", from.occlusionTexture, to.occlusionTexture);
    field("normalTexture", from.normalTexture, to.normalTexture);
    field("blendMode", from.blendMode, to.blendMode);
    field("blendSrc", from.blendSrc, to.blendSrc);
    field("blendDst", from.blendDst, to.blendDst);
    field("blendSrcAlpha", from.blendSrcAlpha, to.blendSrcAlpha);
    field("blendDstAlpha", from.blendDstAlpha, to.blendDstAlpha);
    field("blendOp", from.blendOp, to.blendOp);
    field("blendOpAlpha", from.blendOpAlpha, to.blendOpAlpha);
    field("cullMode", from.cullMode, to.cullMode);
    field("depthWrite", from.depthWrite, to.depthWrite);
    field("depthTest", from.depthTest, to.depthTest);
    field("depthOffsetFactor", from.depthOffsetFactor, to.depthOffsetFactor);
    field("depthOffsetUnits", from.depthOffsetUnits, to.depthOffsetUnits);
    field("sortPriority", from.sortPriority, to.sortPriority);
    field("lighting", from.lighting, to.lighting);
    field("stencil", from.stencil, to.stencil);
    field("colorWrite", from.colorWrite, to.colorWrite);
    field("extraPass", *from.extraPass, *to.extraPass);
    field("emissiveStrength", from.emissiveStrength, to.emissiveStrength);
    field("emissionGI", from.emissionGI, to.emissionGI);
    // the extended lobes field by field (pbr.<lobe>.<field>), each enabled flag before the
    // values of its lobe
    const MaterialPbrExtensions& fromPbr = from.pbr;
    const MaterialPbrExtensions& toPbr = to.pbr;
    if (fromPbr != toPbr) {
        MaterialPbrExtensions& before = const_cast<MaterialPbrExtensions&>(fromPbr);
        MaterialPbrExtensions& after = const_cast<MaterialPbrExtensions&>(toPbr);
        for (const PbrField& pbrField : MaterialPbr::getFields()) {
            const std::string path = "pbr." + MaterialPbr::getFieldPath(pbrField);
            switch (pbrField.type) {
                case PbrFieldType::Bool: field(path.c_str(), *(bool*)pbrField.ref(before), *(bool*)pbrField.ref(after)); break;
                case PbrFieldType::Float: field(path.c_str(), *(float*)pbrField.ref(before), *(float*)pbrField.ref(after)); break;
                case PbrFieldType::Vector2: field(path.c_str(), *(Vector2*)pbrField.ref(before), *(Vector2*)pbrField.ref(after)); break;
                case PbrFieldType::Color: field(path.c_str(), *(Vector3*)pbrField.ref(before), *(Vector3*)pbrField.ref(after)); break;
                case PbrFieldType::Texture: field(path.c_str(), *(Texture*)pbrField.ref(before), *(Texture*)pbrField.ref(after)); break;
                case PbrFieldType::TexCoord: field(path.c_str(), *(int*)pbrField.ref(before), *(int*)pbrField.ref(after)); break;
            }
        }
        // the Vertex Color section (V1 R70)
        field("pbr.vertexColor.use", fromPbr.vertexColor.use, toPbr.vertexColor.use);
        field("pbr.vertexColor.alphaOpacity", fromPbr.vertexColor.alphaOpacity, toPbr.vertexColor.alphaOpacity);
        field("pbr.vertexColor.r", fromPbr.vertexColor.r, toPbr.vertexColor.r);
        field("pbr.vertexColor.g", fromPbr.vertexColor.g, toPbr.vertexColor.g);
        field("pbr.vertexColor.b", fromPbr.vertexColor.b, toPbr.vertexColor.b);
        field("pbr.vertexColor.a", fromPbr.vertexColor.a, toPbr.vertexColor.a);
    }
    return true;
}

bool editor::resolvePresetPalettes(Project& project, Material& material, bool& wroteCopy, std::string& error) {
    wroteCopy = false;
    std::vector<std::pair<std::string, std::string>> slots;
    for (const auto& entry : material.shaderTextures) {
        const std::string path = entry.second.getPath();
        if (path.rfind("builtin:", 0) == 0 && path.find("#ramp:") != std::string::npos) slots.push_back({entry.first, path});
    }
    for (const auto& [uniform, path] : slots) {
        const size_t ramp = path.find("#ramp:");
        pixelart::ResolvedPalette resolved;
        bool wrote = false;
        if (!pixelart::usePalette(project, path.substr(0, ramp), resolved, wrote, error)) return false;
        wroteCopy = wroteCopy || wrote;
        ShaderLibraryValues::setTexture(material.shaderTextures, uniform, resolved.assetPath + path.substr(ramp));
    }
    return true;
}
