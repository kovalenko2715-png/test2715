// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "StreamSchema.h"
#include "component/TerrainComponent.h"
#include "render/LodFade.h"
#include "physics/WorldSettings.h"

#include "reflect/Enums.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <unordered_map>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    const std::vector<std::string> noKeys;

    template<typename K>
    const std::vector<std::string>& lookup(const std::map<K, std::vector<std::string>>& tables, K key) {
        auto it = tables.find(key);
        return it == tables.end() ? noKeys : it->second;
    }

    bool contains(const std::vector<std::string>& keys, const std::string& key) {
        return std::find(keys.begin(), keys.end(), key) != keys.end();
    }

    // An asset reference keeps its GUID next to its path hint: "<key>Guid" is known wherever
    // "<key>" is (docs/specs/S04-asset-identity.md, Stream::encodeAssetRef)
    bool containsOrGuidOf(const std::vector<std::string>& keys, const std::string& key) {
        if (contains(keys, key)) return true;
        static const std::string suffix = "Guid";
        return key.size() > suffix.size() && key.compare(key.size() - suffix.size(), suffix.size(), suffix) == 0 &&
               contains(keys, key.substr(0, key.size() - suffix.size()));
    }

}

// Top-level keys each component's decoder reads: its table's (editor/reflect, knownKeys)
const std::vector<std::string>& StreamSchema::knownFieldKeys(ComponentType type) {
    const reflect::ComponentDesc* desc = reflect::find(type);
    return desc ? reflect::knownKeys(*desc) : noKeys;
}

const std::vector<std::string>& StreamSchema::knownNestedKeys(NestedKind kind) {
    static const std::map<NestedKind, std::vector<std::string>> tables = {
        {NestedKind::Material, {"alphaCutoff", "alphaMode", "baseColorFactor", "baseColorTexCoord", "baseColorTexture", "blendDst", "blendDstAlpha", "blendMode", "blendOp", "blendOpAlpha", "blendSrc", "blendSrcAlpha", "colorWrite", "cullMode", "depthOffsetFactor", "depthOffsetUnits", "depthTest", "depthWrite", "emissionGI", "emissiveFactor", "emissiveStrength", "emissiveTexCoord", "emissiveTexture", "extraPass", "foliageTransmission", "lighting", "metallicFactor", "metallicRoughnessTexCoord", "metallicRoughnessTexture", "name", "normalTexCoord", "normalTexture", "occlusionTexCoord", "occlusionTexture", "pbr", "roughnessFactor", "shader", "shaderFeatures", "shaderGlobalBindings", "shaderPalettes", "shaderParams", "shaderTextures", "sortPriority", "stencil", "stochasticBlendSharpness", "stochasticCellSize", "stochasticContrast", "stochasticRotation", "stochasticTiling", "uvTransform"}},
        {NestedKind::MaterialPass, {"blendDst", "blendDstAlpha", "blendMode", "blendOp", "blendOpAlpha", "blendSrc", "blendSrcAlpha", "colorWrite", "cullMode", "depthOffsetFactor", "depthOffsetUnits", "depthTest", "depthWrite", "order", "shader", "shaderFeatures", "shaderParams", "shaderTextures", "stencil"}},
        {NestedKind::Stencil, {"compare", "depthFail", "fail", "pass", "readMask", "ref", "writeMask"}},
        {NestedKind::Submesh, {"faceCulling", "hasMorphNormal", "hasMorphTangent", "hasMorphTarget", "hasNormalMap", "hasSkinning", "hasTangent", "hasTexCoord1", "hasTexCoord2", "hasTextureRect", "hasVertexColor3", "hasVertexColor4", "material", "normAdjustJoint", "normAdjustWeight", "overrideFields", "primitiveType", "propertyOverrides", "textureRect", "textureShadow", "vertexCount"}},
        // hasEmptyFaces: written before #1018 beside a cube's faces, which it was derived from (any of
        // paths[1..5] empty); read as nothing, so the files that carry it load whole
        {NestedKind::Texture, {"video", "alphaBorder", "camera", "channels", "colorFormat", "cubeMode", "data", "fluid", "guid", "guids", "hasEmptyFaces", "height", "id", "magFilter", "minFilter", "path", "paths", "releaseDataAfterLoad", "size", "source", "svgScale", "textureType", "width", "wrapU", "wrapV"}},
    };
    return lookup(tables, kind);
}

const std::vector<std::string>& StreamSchema::knownRootKeys(RootKind kind) {
    static const std::map<RootKind, std::vector<std::string>> tables = {
        {RootKind::Scene, {"formatVersion", "guid", "formerGuids", "labels", "id", "name", "scene", "sceneType", "mainCamera", "maxValues", "shaderKeys",
            "childScenes", "cppScripts", "cppScriptPaths", "prefabs", "imports", "entities",
            // content-bundles R48: the scene's String Tables
            "stringTables", "stringTablesGuid"}},
        {RootKind::SceneSettings, {"ambientEquatorColor", "ambientGroundColor", "ambientLight2DColor", "ambientLight2DIntensity", "ambientLight2DWithoutLights", "ambientMode", "ambientSkyColor", "backgroundColor", "capsuleShadowIntensity", "capsuleShadowSoftness", "capsuleShadowsEnabled", "defaultLinesShader", "defaultLinesShaderUniforms", "defaultMeshShader", "defaultMeshShaderUniforms", "defaultPointsShader", "defaultPointsShaderUniforms", "defaultSkyShader", "defaultSkyShaderUniforms", "defaultUIShader", "defaultUIShaderUniforms", "depthPrepassEnabled", "enableUIEvents", "fixedResolutionEnabled", "fixedResolutionFilter", "fixedResolutionHeight", "fixedResolutionWidth", "globalIlluminationColor", "globalIlluminationIntensity", "gravity2D", "gravity3D", "htmlUiMsaaSamples", "htmlUiRenderMode", "light2DSteps", "lightState", "litQuality", "maxLightsPerObject", "maxPlanarReflections", "meshLodCrossFade", "meshLodCrossFadeDuration", "meshLodEnabled", "meshLodThreshold", "physicalLightEV100", "physicsInterpolation", "planarReflectionClipOffset", "planarReflectionFarClip", "planarReflectionLayers", "planarReflectionResolution", "planarReflectionShadows", "postProcess", "postProcessing", "sceneColorScale", "shadow2DQuality", "shadowCascadeBlend", "shadowDistance", "shadowFadeFraction", "shadowQuality", "ssaoBias", "ssaoEnabled", "ssaoIntensity", "ssaoRadius", "ssrBlur", "ssrEnabled", "ssrIntensity", "ssrMaxDistance", "ssrMaxSteps", "ssrThickness", "waterWakeArea", "waterWakeFade", "waterWakeResolution",
            "ssaoMethod", "ssaoQuality", "ssaoCombine", "ssaoBentNormals", "ssaoTemporal", "ssaoHalfResolution", "ssaoDepthPyramid",
            // upstream's scene settings (SYNC#4): written away from their defaults
            "canvasScaler", "physics2DSubSteps",
            // S95: the scene's Fixed Timestep override
            "fixedTimestep",
            // S105 R83: baked lighting's reference and bake settings, written away from their defaults
            "bakedLighting", "bakedLightingGuid", "bakeTexelsPerMeter", "bakeMaxAtlasSize", "bakeMaskChannels", "bakeBounceChannels",
            "bakeBounceSamples", "bakeDepthTileSize",
            // docs/specs/baked-probes-and-indirect.md R59: Baked Indirect, Light Probes, Reflection Bounces
            "bakeIndirect", "bakeIndirectBounces", "bakeSkySamples", "bakeIndirectResolution", "bakeLightProbes", "bakeProbeSpacing",
            "bakeMaxProbes", "bakeReflectionBounces"}},
        // prefabInstance and the keys written before it (prefabOverrides...), and the keys of
        // the GameObjects a prefab adds to an instance (addedTo, childIndex...)
        {RootKind::Entity, {"type", "entity", "name", "active", "tag", "layer", "components", "children",
            "prefabInstance", "prefabOverrides", "prefabRemovedGameObjects", "prefabLocalEntities",
            "addedTo", "childIndex", "parentRegistryEntity", "prefabRootRegistryEntity", "prefabPath"}},
        // the editor state an older project.yaml held (Workspace::adoptLegacyProjectState) and
        // its build settings (AppSettings, build.yaml) are read too
        {RootKind::Project, {"formatVersion", "android", "apple", "application", "assetLabels", "assetsDir", "atmosphereQuality", "foliageQuality", "canvasHeight", "canvasWidth", "changedPropertyDefaults", "sharedScriptModules", "cxxStandard", "debug", "device", "dynamicBatching", "excludedFolders", "export", "foliageDistanceScale", "graphics", "htmlUiGlyphAtlasMiB", "htmlUiImageCacheMiB", "htmlUiMsaaSamples", "htmlUiSdfPrimitives", "htmlUiTransformAwareText", "ignoredLayerCollisions", "input", "ios", "layers", "linux", "loading", "luaDir", "macos", "mesh", "mobilePbrTier", "name", "navigation", "packNativeResources", "palettes", "physics2D", "physics3D", "pixelArt", "playerLogging", "presetManager", "runtimeShaders", "savedSearches", "scalingMode", "scenes", "scriptDirs", "shaderCreation", "standalonePrefabs", "startSceneId", "tags", "texture", "textureStrategy", "threading", "titleArt", "versionControl", "versionControlMetadata", "vsync", "web", "windowHeight", "windowIcon", "windowMode", "windowResizable", "windowTitle", "windowWidth", "windows",
            "cmakeBuildJobs", "cmakeCCompiler", "cmakeCxxCompiler", "cmakeGenerator", "selectedScene", "tabs", "terrainEditor",
            // upstream's project.yaml blocks (SYNC#4): the editor writes and reads them
            "audio", "physics3DWorld", "playerCrash", "presentation", "shaderGlobals", "uiScale",
            // Project Settings > Physics / Physics 2D > Queries Hit Triggers (spatial queries)
            "physicsQueries",
            // Project Settings > Physics 2D > New Scenes (physics2d-new-scene-defaults)
            "physics2DNewScenes",
            // S87: Project Settings > Localization
            "localization",
            // S95: Project Settings > Time and Input > Simulate Touch From Mouse
            "time", "simulateTouchFromMouse",
            // Project Settings > Voxels (T6 R7)
            "voxel",
            // Tags and Layers > Sorting Layers and Graphics > Transparency Sort Mode (S52, S94 F5)
            "sortingLayers", "sortingLayerNextId", "transparencySortMode", "transparencySortAxis",
            // S102 R15: Build Settings > Engine Library (build.engineLibrary)
            "build",
            // S103 R21: the drop-in native plugins' per-project values
            "nativePlugins"}},
        {RootKind::Material, {}},
        {RootKind::PrefabHeader, {"type", "version", "guid", "formerGuids", "labels", "nextEntity", "root", "members", "stripped", "followMaterialFiles", "placement"}},
    };
    if (kind == RootKind::Material) {
        // a .material file is one encoded Material
        static const std::vector<std::string> material = [] {
            // the identity of a .material is in the file (S04)
            // and its labels (S25)
            std::vector<std::string> keys = {"formatVersion", "guid", "formerGuids", "labels"};
            const std::vector<std::string>& fields = knownNestedKeys(NestedKind::Material);
            keys.insert(keys.end(), fields.begin(), fields.end());
            return keys;
        }();
        return material;
    }
    if (kind == RootKind::SceneSettings) {
        // and the physics world settings (S96), one key per field of their table
        static const std::vector<std::string> sceneSettings = [] {
            std::vector<std::string> keys = lookup(tables, RootKind::SceneSettings);
            for (const PhysicsWorldSettingField& field : physicsWorldSettingFields()) keys.push_back(field.key);
            return keys;
        }();
        return sceneSettings;
    }
    return lookup(tables, kind);
}

bool StreamSchema::isKnownFieldKey(ComponentType type, const std::string& key) {
    return containsOrGuidOf(knownFieldKeys(type), key);
}

bool StreamSchema::isKnownRootKey(RootKind kind, const std::string& key) {
    return containsOrGuidOf(knownRootKeys(kind), key);
}

bool StreamSchema::isKnownNestedKey(NestedKind kind, const std::string& key) {
    return containsOrGuidOf(knownNestedKeys(kind), key);
}

const char* StreamSchema::nestedKindName(NestedKind kind) {
    switch (kind) {
        case NestedKind::Submesh: return "Submesh";
        case NestedKind::Material: return "Material";
        case NestedKind::MaterialPass: return "MaterialPass";
        case NestedKind::Stencil: return "Stencil";
        case NestedKind::Texture: return "Texture";
    }
    return "";
}

namespace {

    const std::vector<std::pair<std::string, ComponentType>>& componentTypesByName() {
        static const std::vector<std::pair<std::string, ComponentType>> names = [] {
            std::vector<std::pair<std::string, ComponentType>> list;
            for (int type = (int)ComponentType::Transform; type <= (int)LAST_COMPONENT_TYPE; type++) {
                list.emplace_back(Catalog::getComponentName((ComponentType)type, true), (ComponentType)type);
            }
            return list;
        }();
        return names;
    }

}

const std::vector<std::string>& StreamSchema::componentNames() {
    static const std::vector<std::string> names = [] {
        std::vector<std::string> list;
        for (const auto& [name, type] : componentTypesByName())
            list.push_back(name);
        return list;
    }();
    return names;
}

bool StreamSchema::findComponentType(const std::string& name, ComponentType& type) {
    for (const auto& [candidate, candidateType] : componentTypesByName()) {
        if (candidate == name) {
            type = candidateType;
            return true;
        }
    }
    return false;
}

// ---- enum tables (the names written first, older spellings as aliases) ----
// Never destroyed (a reference to a table made with new): a Project torn down by an exit() while
// the editor still runs (Xlib's fatal IO error) encodes with them after the function-local statics
// made later than the static App are gone (#646: a heap-use-after-free at exit under ASan)

const EnumTable<ActionState>& StreamSchema::actionState() {
    static const EnumTable<ActionState>& table = *new EnumTable<ActionState>(reflect::enums::kActionState);
    return table;
}

const EnumTable<AnchorPreset>& StreamSchema::anchorPreset() {
    static const EnumTable<AnchorPreset>& table = *new EnumTable<AnchorPreset>(reflect::enums::kAnchorPreset);
    return table;
}

const EnumTable<AttributeDataType>& StreamSchema::attributeDataType() {
    static const EnumTable<AttributeDataType>& table = *new EnumTable<AttributeDataType>("AttributeDataType", {
        {AttributeDataType::BYTE, "byte"},
        {AttributeDataType::UNSIGNED_BYTE, "unsigned_byte"},
        {AttributeDataType::SHORT, "short"},
        {AttributeDataType::UNSIGNED_SHORT, "unsigned_short"},
        {AttributeDataType::INT, "int"},
        {AttributeDataType::UNSIGNED_INT, "unsigned_int"},
        {AttributeDataType::FLOAT, "float"},
        {AttributeDataType::HALF, "half"},
    }, AttributeDataType::FLOAT);
    return table;
}

const EnumTable<AttributeType>& StreamSchema::attributeType() {
    static const EnumTable<AttributeType>& table = *new EnumTable<AttributeType>("AttributeType", {
        {AttributeType::INDEX, "index"},
        {AttributeType::POSITION, "position"},
        {AttributeType::TEXCOORD1, "texcoord1"},
        {AttributeType::TEXCOORD2, "texcoord2"},
        {AttributeType::NORMAL, "normal"},
        {AttributeType::TANGENT, "tangent"},
        {AttributeType::COLOR, "color"},
        {AttributeType::POINTSIZE, "pointsize"},
        {AttributeType::POINTROTATION, "pointrotation"},
        {AttributeType::TEXTURERECT, "texturerect"},
        {AttributeType::BONEWEIGHTS, "boneweights"},
        {AttributeType::BONEIDS, "boneids"},
        {AttributeType::MORPHTARGET0, "morphtarget0"},
        {AttributeType::MORPHTARGET1, "morphtarget1"},
        {AttributeType::MORPHTARGET2, "morphtarget2"},
        {AttributeType::MORPHTARGET3, "morphtarget3"},
        {AttributeType::MORPHTARGET4, "morphtarget4"},
        {AttributeType::MORPHTARGET5, "morphtarget5"},
        {AttributeType::MORPHTARGET6, "morphtarget6"},
        {AttributeType::MORPHTARGET7, "morphtarget7"},
        {AttributeType::MORPHNORMAL0, "morphnormal0"},
        {AttributeType::MORPHNORMAL1, "morphnormal1"},
        {AttributeType::MORPHNORMAL2, "morphnormal2"},
        {AttributeType::MORPHNORMAL3, "morphnormal3"},
        {AttributeType::MORPHTANGENT0, "morphtangent0"},
        {AttributeType::MORPHTANGENT1, "morphtangent1"},
        {AttributeType::INSTANCEMATRIXCOL1, "instancematrixcol1"},
        {AttributeType::INSTANCEMATRIXCOL2, "instancematrixcol2"},
        {AttributeType::INSTANCEMATRIXCOL3, "instancematrixcol3"},
        {AttributeType::INSTANCEMATRIXCOL4, "instancematrixcol4"},
        {AttributeType::INSTANCECOLOR, "instancecolor"},
        {AttributeType::INSTANCETEXTURERECT, "instancetexturerect"},
        {AttributeType::TERRAINNODEPOSITION, "terrainnodeposition"},
        {AttributeType::TERRAINNODESIZE, "terrainnodesize"},
        {AttributeType::TERRAINNODERANGE, "terrainnoderange"},
        {AttributeType::TERRAINNODERESOLUTION, "terrainnoderesolution"},
        {AttributeType::SMOOTHNORMAL, "smoothnormal"},
        {AttributeType::VAT_INDEX, "vatindex"},
        {AttributeType::INSTANCEVAT0, "instancevat0"},
        {AttributeType::INSTANCEPACKED0, "instancepacked0"},
        {AttributeType::INSTANCEPACKED1, "instancepacked1"},
        {AttributeType::INSTANCEPACKED2, "instancepacked2"},
        {AttributeType::INSTANCEPACKED3, "instancepacked3"},
        {AttributeType::INSTANCEVAT1, "instancevat1"},
        {AttributeType::PARTICLECORNER, "particlecorner"},
        {AttributeType::PARTICLEPOSITION, "particleposition"},
        {AttributeType::PARTICLECOLOR, "particlecolor"},
        {AttributeType::PARTICLESIZE, "particlesize"},
        {AttributeType::PARTICLEROTATIONFRAME, "particlerotationframe"},
        {AttributeType::PARTICLEVELOCITY, "particlevelocity"},
        {AttributeType::PARTICLEROTATION, "particlerotation"},
        {AttributeType::PARTICLECUSTOM, "particlecustom"},
        {AttributeType::LINETANGENTIN, "linetangentin"},
        {AttributeType::LINETANGENTOUT, "linetangentout"},
        {AttributeType::LINEPARAMS, "lineparams"},
        {AttributeType::SPRITEFX, "spritefx"},
        {AttributeType::FRAMERECT, "framerect"},
        {AttributeType::SNAPPIVOT, "snappivot"},
        {AttributeType::INSTANCESPRITEFX, "instancespritefx"},
        {AttributeType::INSTANCESNAPPIVOT, "instancesnappivot"},
    }, AttributeType::POSITION);
    return table;
}

const EnumTable<AudioSourceAttenuation>& StreamSchema::audioSourceAttenuation() {
    static const EnumTable<AudioSourceAttenuation>& table = *new EnumTable<AudioSourceAttenuation>(reflect::enums::kAudioSourceAttenuation);
    return table;
}

const EnumTable<AudioSourceState>& StreamSchema::audioSourceState() {
    static const EnumTable<AudioSourceState>& table = *new EnumTable<AudioSourceState>(reflect::enums::kAudioSourceState);
    return table;
}

const EnumTable<BodyType>& StreamSchema::bodyType() {
    static const EnumTable<BodyType>& table = *new EnumTable<BodyType>(reflect::enums::kBodyType);
    return table;
}

const EnumTable<BufferType>& StreamSchema::bufferType() {
    static const EnumTable<BufferType>& table = *new EnumTable<BufferType>("BufferType", {
        {BufferType::VERTEX_BUFFER, "vertex_buffer"},
        {BufferType::INDEX_BUFFER, "index_buffer"},
        {BufferType::STORAGE_BUFFER, "storage_buffer"},
    }, BufferType::VERTEX_BUFFER);
    return table;
}

const EnumTable<BufferUsage>& StreamSchema::bufferUsage() {
    static const EnumTable<BufferUsage>& table = *new EnumTable<BufferUsage>("BufferUsage", {
        {BufferUsage::IMMUTABLE, "immutable"},
        {BufferUsage::DYNAMIC, "dynamic"},
        {BufferUsage::STREAM, "stream"},
    }, BufferUsage::IMMUTABLE);
    return table;
}

const EnumTable<CameraType>& StreamSchema::cameraType() {
    static const EnumTable<CameraType>& table = *new EnumTable<CameraType>(reflect::enums::kCameraType);
    return table;
}

const EnumTable<Collider2DType>& StreamSchema::collider2DType() {
    static const EnumTable<Collider2DType>& table = *new EnumTable<Collider2DType>(reflect::enums::kCollider2DType);
    return table;
}

const EnumTable<Collider3DType>& StreamSchema::collider3DType() {
    static const EnumTable<Collider3DType>& table = *new EnumTable<Collider3DType>(reflect::enums::kCollider3DType);
    return table;
}

const EnumTable<CullingMode>& StreamSchema::cullingMode() {
    static const EnumTable<CullingMode>& table = *new EnumTable<CullingMode>(reflect::enums::kCullingMode);
    return table;
}

const EnumTable<LodFadeMode>& StreamSchema::lodFadeMode() {
    static const EnumTable<LodFadeMode>& table = *new EnumTable<LodFadeMode>(reflect::enums::kLodFadeMode);
    return table;
}

const EnumTable<EaseType>& StreamSchema::easeType() {
    static const EnumTable<EaseType>& table = *new EnumTable<EaseType>(reflect::enums::kEaseType);
    return table;
}

const EnumTable<FluidOutput>& StreamSchema::fluidOutput() {
    static const EnumTable<FluidOutput>& table = *new EnumTable<FluidOutput>(reflect::enums::kFluidOutput);
    return table;
}

const EnumTable<FogType>& StreamSchema::fogType() {
    static const EnumTable<FogType>& table = *new EnumTable<FogType>(reflect::enums::kFogType);
    return table;
}

const EnumTable<FogColorMode>& StreamSchema::fogColorMode() {
    static const EnumTable<FogColorMode>& table = *new EnumTable<FogColorMode>(reflect::enums::kFogColorMode);
    return table;
}

// ---- navigation (S19): from their reflection tables (editor/reflect/components/NavigationReflect.cpp)
const EnumTable<NavCollectObjects>& StreamSchema::navCollectObjects() {
    static const EnumTable<NavCollectObjects>& table = *new EnumTable<NavCollectObjects>(reflect::enums::kNavCollectObjects);
    return table;
}

const EnumTable<NavUseGeometry>& StreamSchema::navUseGeometry() {
    static const EnumTable<NavUseGeometry>& table = *new EnumTable<NavUseGeometry>(reflect::enums::kNavUseGeometry);
    return table;
}

const EnumTable<nav::NavPlane>& StreamSchema::navPlane() {
    static const EnumTable<nav::NavPlane>& table = *new EnumTable<nav::NavPlane>(reflect::enums::kNavPlane);
    return table;
}

const EnumTable<nav::AvoidanceQuality>& StreamSchema::navAvoidanceQuality() {
    static const EnumTable<nav::AvoidanceQuality>& table = *new EnumTable<nav::AvoidanceQuality>(reflect::enums::kNavAvoidanceQuality);
    return table;
}

const EnumTable<NavAgentDriver>& StreamSchema::navAgentDriver() {
    static const EnumTable<NavAgentDriver>& table = *new EnumTable<NavAgentDriver>(reflect::enums::kNavAgentDriver);
    return table;
}

const EnumTable<NavObstacleShape>& StreamSchema::navObstacleShape() {
    static const EnumTable<NavObstacleShape>& table = *new EnumTable<NavObstacleShape>(reflect::enums::kNavObstacleShape);
    return table;
}

const EnumTable<NavModifierInclusion>& StreamSchema::navModifierInclusion() {
    static const EnumTable<NavModifierInclusion>& table = *new EnumTable<NavModifierInclusion>(reflect::enums::kNavModifierInclusion);
    return table;
}

const EnumTable<nav::GridLayout>& StreamSchema::navGridLayout() {
    static const EnumTable<nav::GridLayout>& table = *new EnumTable<nav::GridLayout>(reflect::enums::kNavGridLayout);
    return table;
}

const EnumTable<nav::GridMovement>& StreamSchema::navGridMovement() {
    static const EnumTable<nav::GridMovement>& table = *new EnumTable<nav::GridMovement>(reflect::enums::kNavGridMovement);
    return table;
}

const EnumTable<NavGridSource>& StreamSchema::navGridSource() {
    static const EnumTable<NavGridSource>& table = *new EnumTable<NavGridSource>(reflect::enums::kNavGridSource);
    return table;
}

const EnumTable<WaterVolumeWaves>& StreamSchema::waterVolumeWaves() {
    static const EnumTable<WaterVolumeWaves>& table = *new EnumTable<WaterVolumeWaves>(reflect::enums::kWaterVolumeWaves);
    return table;
}

const EnumTable<BuoyancyColumns>& StreamSchema::buoyancyColumns() {
    static const EnumTable<BuoyancyColumns>& table = *new EnumTable<BuoyancyColumns>(reflect::enums::kBuoyancyColumns);
    return table;
}

const EnumTable<ForceFieldShapeType>& StreamSchema::forceFieldShape() {
    static const EnumTable<ForceFieldShapeType>& table = *new EnumTable<ForceFieldShapeType>(reflect::enums::kForceFieldShape);
    return table;
}

const EnumTable<ForceFieldKind>& StreamSchema::forceFieldKind() {
    static const EnumTable<ForceFieldKind>& table = *new EnumTable<ForceFieldKind>(reflect::enums::kForceFieldKind);
    return table;
}

const EnumTable<FogVolumeShape>& StreamSchema::fogVolumeShape() {
    static const EnumTable<FogVolumeShape>& table = *new EnumTable<FogVolumeShape>(reflect::enums::kFogVolumeShape);
    return table;
}

const EnumTable<FogVolumeFalloff>& StreamSchema::fogVolumeFalloff() {
    static const EnumTable<FogVolumeFalloff>& table = *new EnumTable<FogVolumeFalloff>(reflect::enums::kFogVolumeFalloff);
    return table;
}

const EnumTable<CloudsPreset>& StreamSchema::cloudsPreset() {
    static const EnumTable<CloudsPreset>& table = *new EnumTable<CloudsPreset>(reflect::enums::kCloudsPreset);
    return table;
}

const EnumTable<CloudsRendering>& StreamSchema::cloudsRendering() {
    static const EnumTable<CloudsRendering>& table = *new EnumTable<CloudsRendering>(reflect::enums::kCloudsRendering);
    return table;
}

const EnumTable<FoliageQuality>& StreamSchema::foliageQuality() {
    static const EnumTable<FoliageQuality>& table = *new EnumTable<FoliageQuality>("FoliageQuality", {
        {FoliageQuality::LOW, "low"},
        {FoliageQuality::MEDIUM, "medium"},
        {FoliageQuality::HIGH, "high"},
    }, FoliageQuality::HIGH);
    return table;
}

const EnumTable<AtmosphereQuality>& StreamSchema::atmosphereQuality() {
    static const EnumTable<AtmosphereQuality>& table = *new EnumTable<AtmosphereQuality>("AtmosphereQuality", {
        {AtmosphereQuality::OFF, "off"},
        {AtmosphereQuality::LOW, "low"},
        {AtmosphereQuality::MEDIUM, "medium"},
        {AtmosphereQuality::HIGH, "high"},
    }, AtmosphereQuality::HIGH);
    return table;
}

const EnumTable<AtmosphereQualityOverride>& StreamSchema::atmosphereQualityOverride() {
    static const EnumTable<AtmosphereQualityOverride>& table = *new EnumTable<AtmosphereQualityOverride>(reflect::enums::kAtmosphereQualityOverride);
    return table;
}

const EnumTable<Joint2DType>& StreamSchema::joint2DType() {
    static const EnumTable<Joint2DType>& table = *new EnumTable<Joint2DType>(reflect::enums::kJoint2DType);
    return table;
}

const EnumTable<Joint3DType>& StreamSchema::joint3DType() {
    static const EnumTable<Joint3DType>& table = *new EnumTable<Joint3DType>(reflect::enums::kJoint3DType);
    return table;
}

const EnumTable<LatticeInterpolation>& StreamSchema::latticeInterpolation() {
    static const EnumTable<LatticeInterpolation>& table = *new EnumTable<LatticeInterpolation>(reflect::enums::kLatticeInterpolation);
    return table;
}

const EnumTable<LatticeJiggleAnchor>& StreamSchema::latticeJiggleAnchor() {
    static const EnumTable<LatticeJiggleAnchor>& table = *new EnumTable<LatticeJiggleAnchor>(reflect::enums::kLatticeJiggleAnchor);
    return table;
}

const EnumTable<LatticeMaskChannel>& StreamSchema::latticeMaskChannel() {
    static const EnumTable<LatticeMaskChannel>& table = *new EnumTable<LatticeMaskChannel>(reflect::enums::kLatticeMaskChannel);
    return table;
}

const EnumTable<LatticeOutside>& StreamSchema::latticeOutside() {
    static const EnumTable<LatticeOutside>& table = *new EnumTable<LatticeOutside>(reflect::enums::kLatticeOutside);
    return table;
}

const EnumTable<LatticeStage>& StreamSchema::latticeStage() {
    static const EnumTable<LatticeStage>& table = *new EnumTable<LatticeStage>(reflect::enums::kLatticeStage);
    return table;
}

const EnumTable<LayoutGroupType>& StreamSchema::layoutGroupType() {
    static const EnumTable<LayoutGroupType>& table = *new EnumTable<LayoutGroupType>(reflect::enums::kLayoutGroupType);
    return table;
}

const EnumTable<LightShading>& StreamSchema::lightShading() {
    static const EnumTable<LightShading>& table = *new EnumTable<LightShading>(reflect::enums::kLightShading);
    return table;
}

const EnumTable<LightState>& StreamSchema::lightState() {
    static const EnumTable<LightState>& table = *new EnumTable<LightState>("LightState", {
        {LightState::OFF, "off"},
        {LightState::ON, "on"},
        {LightState::AUTO, "auto"},
    }, LightState::AUTO);
    return table;
}

const EnumTable<LightUnit>& StreamSchema::lightUnit() {
    static const EnumTable<LightUnit>& table = *new EnumTable<LightUnit>(reflect::enums::kLightUnit);
    return table;
}

const EnumTable<LitQuality>& StreamSchema::litQuality() {
    static const EnumTable<LitQuality>& table = *new EnumTable<LitQuality>("LitQuality", {
        {LitQuality::STANDARD, "standard"},
        {LitQuality::HIGH, "high"},
    }, LitQuality::STANDARD);
    return table;
}

const EnumTable<AmbientMode>& StreamSchema::ambientMode() {
    static const EnumTable<AmbientMode>& table = *new EnumTable<AmbientMode>("AmbientMode", {
        {AmbientMode::COLOR, "color"},
        {AmbientMode::GRADIENT, "gradient"},
    }, AmbientMode::COLOR);
    return table;
}

const EnumTable<SSAOMethod>& StreamSchema::ssaoMethod() {
    static const EnumTable<SSAOMethod>& table = *new EnumTable<SSAOMethod>("SSAOMethod", {
        {SSAOMethod::CLASSIC, "classic"},
        {SSAOMethod::CORTAO, "cortao"},
    }, SSAOMethod::CLASSIC);
    return table;
}

const EnumTable<SSAOQuality>& StreamSchema::ssaoQuality() {
    static const EnumTable<SSAOQuality>& table = *new EnumTable<SSAOQuality>("SSAOQuality", {
        {SSAOQuality::LOW, "low"},
        {SSAOQuality::MEDIUM, "medium"},
        {SSAOQuality::HIGH, "high"},
    }, SSAOQuality::MEDIUM);
    return table;
}

const EnumTable<SSAOCombine>& StreamSchema::ssaoCombine() {
    static const EnumTable<SSAOCombine>& table = *new EnumTable<SSAOCombine>("SSAOCombine", {
        {SSAOCombine::MULTIPLY, "multiply"},
        {SSAOCombine::MINIMUM, "minimum"},
    }, SSAOCombine::MULTIPLY);
    return table;
}

const EnumTable<PbrTier>& StreamSchema::pbrTier() {
    static const EnumTable<PbrTier>& table = *new EnumTable<PbrTier>("PbrTier", {
        {PbrTier::FULL, "full"},
        {PbrTier::REDUCED, "reduced"},
    }, PbrTier::REDUCED);
    return table;
}

const EnumTable<LightType>& StreamSchema::lightType() {
    static const EnumTable<LightType>& table = *new EnumTable<LightType>(reflect::enums::kLightType);
    return table;
}

const EnumTable<MaterialAlphaMode>& StreamSchema::materialAlphaMode() {
    static const EnumTable<MaterialAlphaMode>& table = *new EnumTable<MaterialAlphaMode>(reflect::enums::kMaterialAlphaMode);
    return table;
}

const EnumTable<MaterialBlendMode>& StreamSchema::materialBlendMode() {
    static const EnumTable<MaterialBlendMode>& table = *new EnumTable<MaterialBlendMode>(reflect::enums::kMaterialBlendMode);
    return table;
}

const EnumTable<MaterialBlendFactor>& StreamSchema::materialBlendFactor() {
    static const EnumTable<MaterialBlendFactor>& table = *new EnumTable<MaterialBlendFactor>(reflect::enums::kMaterialBlendFactor);
    return table;
}

const EnumTable<MaterialBlendOp>& StreamSchema::materialBlendOp() {
    static const EnumTable<MaterialBlendOp>& table = *new EnumTable<MaterialBlendOp>(reflect::enums::kMaterialBlendOp);
    return table;
}

const EnumTable<MaterialCullMode>& StreamSchema::materialCullMode() {
    static const EnumTable<MaterialCullMode>& table = *new EnumTable<MaterialCullMode>(reflect::enums::kMaterialCullMode);
    return table;
}

const EnumTable<MaterialDepthTest>& StreamSchema::materialDepthTest() {
    static const EnumTable<MaterialDepthTest>& table = *new EnumTable<MaterialDepthTest>(reflect::enums::kMaterialDepthTest);
    return table;
}

const EnumTable<MaterialDepthWrite>& StreamSchema::materialDepthWrite() {
    static const EnumTable<MaterialDepthWrite>& table = *new EnumTable<MaterialDepthWrite>(reflect::enums::kMaterialDepthWrite);
    return table;
}

const EnumTable<MaterialLighting>& StreamSchema::materialLighting() {
    static const EnumTable<MaterialLighting>& table = *new EnumTable<MaterialLighting>(reflect::enums::kMaterialLighting);
    return table;
}

const EnumTable<LightProbeUsage>& StreamSchema::lightProbeUsage() {
    static const EnumTable<LightProbeUsage>& table = *new EnumTable<LightProbeUsage>(reflect::enums::kLightProbeUsage);
    return table;
}

const EnumTable<MaterialEmissionGI>& StreamSchema::materialEmissionGI() {
    static const EnumTable<MaterialEmissionGI>& table = *new EnumTable<MaterialEmissionGI>(reflect::enums::kMaterialEmissionGI);
    return table;
}

const EnumTable<TerrainQualitySetting>& StreamSchema::terrainQualitySetting() {
    static const EnumTable<TerrainQualitySetting>& table = *new EnumTable<TerrainQualitySetting>(reflect::enums::kTerrainQualitySetting);
    return table;
}

const EnumTable<TerrainOffscreenShadows>& StreamSchema::terrainOffscreenShadows() {
    static const EnumTable<TerrainOffscreenShadows>& table = *new EnumTable<TerrainOffscreenShadows>(reflect::enums::kTerrainOffscreenShadows);
    return table;
}

const EnumTable<TerrainMacroMode>& StreamSchema::terrainMacroMode() {
    static const EnumTable<TerrainMacroMode>& table = *new EnumTable<TerrainMacroMode>(reflect::enums::kTerrainMacroMode);
    return table;
}

const EnumTable<TerrainCliffProjection>& StreamSchema::terrainCliffProjection() {
    static const EnumTable<TerrainCliffProjection>& table = *new EnumTable<TerrainCliffProjection>(reflect::enums::kTerrainCliffProjection);
    return table;
}

const EnumTable<MaterialPassOrder>& StreamSchema::materialPassOrder() {
    static const EnumTable<MaterialPassOrder>& table = *new EnumTable<MaterialPassOrder>(reflect::enums::kMaterialPassOrder);
    return table;
}

const EnumTable<MaterialStencilCompare>& StreamSchema::materialStencilCompare() {
    static const EnumTable<MaterialStencilCompare>& table = *new EnumTable<MaterialStencilCompare>(reflect::enums::kMaterialStencilCompare);
    return table;
}

const EnumTable<MaterialStencilOp>& StreamSchema::materialStencilOp() {
    static const EnumTable<MaterialStencilOp>& table = *new EnumTable<MaterialStencilOp>(reflect::enums::kMaterialStencilOp);
    return table;
}

const EnumTable<ParticleEmitterShape>& StreamSchema::particleEmitterShape() {
    static const EnumTable<ParticleEmitterShape>& table = *new EnumTable<ParticleEmitterShape>(reflect::enums::kParticleEmitterShape);
    return table;
}

const EnumTable<SpriteDrawMode>& StreamSchema::spriteDrawMode() {
    static const EnumTable<SpriteDrawMode>& table = *new EnumTable<SpriteDrawMode>(reflect::enums::kSpriteDrawMode);
    return table;
}

const EnumTable<PivotPreset>& StreamSchema::pivotPreset() {
    static const EnumTable<PivotPreset>& table = *new EnumTable<PivotPreset>(reflect::enums::kPivotPreset);
    return table;
}

const EnumTable<PrimitiveType>& StreamSchema::primitiveType() {
    static const EnumTable<PrimitiveType>& table = *new EnumTable<PrimitiveType>(reflect::enums::kPrimitiveType);
    return table;
}

const EnumTable<ProgressbarType>& StreamSchema::progressbarType() {
    static const EnumTable<ProgressbarType>& table = *new EnumTable<ProgressbarType>(reflect::enums::kProgressbarType);
    return table;
}

const EnumTable<RigidbodyMotionQuality>& StreamSchema::rigidbodyMotionQuality() {
    static const EnumTable<RigidbodyMotionQuality>& table = *new EnumTable<RigidbodyMotionQuality>(reflect::enums::kRigidbodyMotionQuality);
    return table;
}

const EnumTable<Scaling>& StreamSchema::scalingMode() {
    static const EnumTable<Scaling>& table = *new EnumTable<Scaling>("Scaling", {
        {Scaling::FITWIDTH, "fitwidth"},
        {Scaling::FITHEIGHT, "fitheight"},
        {Scaling::LETTERBOX, "letterbox"},
        {Scaling::CROP, "crop"},
        {Scaling::STRETCH, "stretch"},
        {Scaling::NATIVE, "native"},
        {Scaling::INTEGER, "integer"},
        {Scaling::INTEGER_EXPAND, "integer_expand"},
    }, Scaling::FITWIDTH);
    return table;
}

const EnumTable<UIRenderMode>& StreamSchema::uiRenderMode() {
    static const EnumTable<UIRenderMode>& table = *new EnumTable<UIRenderMode>("UIRenderMode", {
        {UIRenderMode::OVERLAY, "overlay"},
        {UIRenderMode::CAMERA, "camera"},
        {UIRenderMode::OVERLAY_ABOVE_LAYERS, "overlay_above_layers"},
    }, UIRenderMode::OVERLAY);
    return table;
}

const EnumTable<SceneColorScale>& StreamSchema::sceneColorScale() {
    static const EnumTable<SceneColorScale>& table = *new EnumTable<SceneColorScale>("SceneColorScale", {
        {SceneColorScale::FULL, "full"},
        {SceneColorScale::HALF, "half"},
    }, SceneColorScale::HALF);
    return table;
}

const EnumTable<WaterWakeResolution>& StreamSchema::waterWakeResolution() {
    static const EnumTable<WaterWakeResolution>& table = *new EnumTable<WaterWakeResolution>("WaterWakeResolution", {
        {WaterWakeResolution::AUTO, "auto"},
        {WaterWakeResolution::LOW, "low"},
        {WaterWakeResolution::MEDIUM, "medium"},
        {WaterWakeResolution::HIGH, "high"},
    }, WaterWakeResolution::AUTO);
    return table;
}

const EnumTable<PlanarReflectionResolution>& StreamSchema::planarReflectionResolution() {
    static const EnumTable<PlanarReflectionResolution>& table = *new EnumTable<PlanarReflectionResolution>("PlanarReflectionResolution", {
        {PlanarReflectionResolution::OFF, "off"},
        {PlanarReflectionResolution::QUARTER, "quarter"},
        {PlanarReflectionResolution::HALF, "half"},
        {PlanarReflectionResolution::FULL, "full"},
    }, PlanarReflectionResolution::HALF);
    return table;
}

const EnumTable<SceneType>& StreamSchema::sceneType() {
    static const EnumTable<SceneType>& table = *new EnumTable<SceneType>("SceneType", {
        {SceneType::SCENE_3D, "scene_3d"},
        {SceneType::SCENE_2D, "scene_2d"},
        {SceneType::SCENE_UI, "scene_ui"},
    }, SceneType::SCENE_3D);
    return table;
}

const EnumTable<ScriptPropertyType>& StreamSchema::scriptPropertyType() {
    static const EnumTable<ScriptPropertyType>& table = *new EnumTable<ScriptPropertyType>("ScriptPropertyType", {
        {ScriptPropertyType::Bool, "Bool"},
        {ScriptPropertyType::Int, "Int"},
        {ScriptPropertyType::Float, "Float"},
        {ScriptPropertyType::String, "String"},
        {ScriptPropertyType::Vector2, "Vector2"},
        {ScriptPropertyType::Vector3, "Vector3"},
        {ScriptPropertyType::Vector4, "Vector4"},
        {ScriptPropertyType::Color3, "Color3"},
        {ScriptPropertyType::Color4, "Color4"},
        {ScriptPropertyType::EntityReference, "EntityReference"},
        {ScriptPropertyType::Prefab, "Prefab"},
        {ScriptPropertyType::Asset, "Asset"},
        {ScriptPropertyType::List, "List"},
        {ScriptPropertyType::Enum, "Enum"},
    }, ScriptPropertyType::Bool);
    return table;
}

const EnumTable<ScriptType>& StreamSchema::scriptType() {
    static const EnumTable<ScriptType>& table = *new EnumTable<ScriptType>(reflect::enums::kScriptType);
    return table;
}

const EnumTable<ScrollbarType>& StreamSchema::scrollbarType() {
    static const EnumTable<ScrollbarType>& table = *new EnumTable<ScrollbarType>(reflect::enums::kScrollbarType);
    return table;
}

const EnumTable<ShadowCaster2DShape>& StreamSchema::shadowCaster2DShape() {
    static const EnumTable<ShadowCaster2DShape>& table = *new EnumTable<ShadowCaster2DShape>(reflect::enums::kShadowCaster2DShape);
    return table;
}

const EnumTable<ShadowQuality>& StreamSchema::shadowQuality() {
    static const EnumTable<ShadowQuality>& table = *new EnumTable<ShadowQuality>("ShadowQuality", {
        {ShadowQuality::NONE, "none"},
        {ShadowQuality::LOW, "low"},
        {ShadowQuality::MEDIUM, "medium"},
        {ShadowQuality::HIGH, "high"},
        {ShadowQuality::AUTO, "auto"},
        {ShadowQuality::ULTRA, "ultra"},
    }, ShadowQuality::AUTO);
    return table;
}

const EnumTable<ShadowUpdateMode>& StreamSchema::shadowUpdateMode() {
    static const EnumTable<ShadowUpdateMode>& table = *new EnumTable<ShadowUpdateMode>(reflect::enums::kShadowUpdateMode);
    return table;
}

const EnumTable<CascadeSplitMode>& StreamSchema::cascadeSplitMode() {
    static const EnumTable<CascadeSplitMode>& table = *new EnumTable<CascadeSplitMode>(reflect::enums::kCascadeSplitMode);
    return table;
}

const EnumTable<ShadowTier>& StreamSchema::shadowTier() {
    static const EnumTable<ShadowTier>& table = *new EnumTable<ShadowTier>("ShadowTier", {
        {ShadowTier::LOW, "low"},
        {ShadowTier::MEDIUM, "medium"},
        {ShadowTier::HIGH, "high"},
        {ShadowTier::ULTRA, "ultra"},
    }, ShadowTier::HIGH);
    return table;
}

const EnumTable<TerrainBrushFalloff>& StreamSchema::terrainBrushFalloff() {
    static const EnumTable<TerrainBrushFalloff>& table = *new EnumTable<TerrainBrushFalloff>("TerrainBrushFalloff", {
        {TerrainBrushFalloff::Smooth, "Smooth"},
        {TerrainBrushFalloff::Linear, "Linear"},
        {TerrainBrushFalloff::Constant, "Constant"},
    }, TerrainBrushFalloff::Smooth);
    return table;
}

const EnumTable<TerrainBrushMode>& StreamSchema::terrainBrushMode() {
    static const EnumTable<TerrainBrushMode>& table = *new EnumTable<TerrainBrushMode>("TerrainBrushMode", {
        {TerrainBrushMode::Raise, "Raise"},
        {TerrainBrushMode::Lower, "Lower"},
        {TerrainBrushMode::Smooth, "Smooth"},
        {TerrainBrushMode::Flatten, "Flatten"},
        {TerrainBrushMode::Sharpen, "Sharpen"},
        {TerrainBrushMode::Noise, "Noise"},
        {TerrainBrushMode::Terrace, "Terrace"},
        {TerrainBrushMode::Stamp, "Stamp"},
        {TerrainBrushMode::Erode, "Erode"},
        {TerrainBrushMode::Ramp, "Ramp"},
        {TerrainBrushMode::PaintBase, "PaintBase"},
        {TerrainBrushMode::PaintLayer, "PaintLayer"},
        {TerrainBrushMode::PaintDensity, "PaintDensity"},
        {TerrainBrushMode::EraseDensity, "EraseDensity"},
        {TerrainBrushMode::PlaceObject, "PlaceObject"},
        {TerrainBrushMode::EraseObject, "EraseObject"},
        {TerrainBrushMode::CutHole, "CutHole"},
        {TerrainBrushMode::FillHole, "FillHole"},
    }, TerrainBrushMode::Raise, {
        {TerrainBrushMode::PaintLayer, "PaintRed"},
        {TerrainBrushMode::PaintLayer, "PaintGreen"},
        {TerrainBrushMode::PaintLayer, "PaintBlue"},
    });
    return table;
}

const EnumTable<TerrainBrushShape>& StreamSchema::terrainBrushShape() {
    static const EnumTable<TerrainBrushShape>& table = *new EnumTable<TerrainBrushShape>("TerrainBrushShape", {
        {TerrainBrushShape::Circle, "Circle"},
        {TerrainBrushShape::Square, "Square"},
    }, TerrainBrushShape::Circle);
    return table;
}

const EnumTable<TextureAlphaBorder>& StreamSchema::textureAlphaBorder() {
    static const EnumTable<TextureAlphaBorder>& table = *new EnumTable<TextureAlphaBorder>(reflect::enums::kTextureAlphaBorder);
    return table;
}

const EnumTable<TextureFilter>& StreamSchema::textureFilter() {
    static const EnumTable<TextureFilter>& table = *new EnumTable<TextureFilter>(reflect::enums::kTextureFilter);
    return table;
}

const EnumTable<TextureStrategy>& StreamSchema::textureStrategy() {
    static const EnumTable<TextureStrategy>& table = *new EnumTable<TextureStrategy>("TextureStrategy", {
        {TextureStrategy::FIT, "fit"},
        {TextureStrategy::RESIZE, "resize"},
        {TextureStrategy::NONE, "none"},
    }, TextureStrategy::NONE);
    return table;
}

const EnumTable<TextureWrap>& StreamSchema::textureWrap() {
    static const EnumTable<TextureWrap>& table = *new EnumTable<TextureWrap>(reflect::enums::kTextureWrap);
    return table;
}

const EnumTable<UIDocumentRenderMode>& StreamSchema::uiDocumentRenderMode() {
    static const EnumTable<UIDocumentRenderMode>& table = *new EnumTable<UIDocumentRenderMode>(reflect::enums::kUIDocumentRenderMode);
    return table;
}

const EnumTable<UIEventState>& StreamSchema::uiEventState() {
    static const EnumTable<UIEventState>& table = *new EnumTable<UIEventState>(reflect::enums::kUIEventState);
    return table;
}

const EnumTable<WindingOrder>& StreamSchema::windingOrder() {
    static const EnumTable<WindingOrder>& table = *new EnumTable<WindingOrder>(reflect::enums::kWindingOrder);
    return table;
}

const EnumTable<WindowMode>& StreamSchema::windowMode() {
    static const EnumTable<WindowMode>& table = *new EnumTable<WindowMode>("WindowMode", {
        {WindowMode::WINDOWED, "windowed"},
        {WindowMode::MAXIMIZED, "maximized"},
        {WindowMode::FULLSCREEN, "fullscreen"},
    }, WindowMode::WINDOWED);
    return table;
}
