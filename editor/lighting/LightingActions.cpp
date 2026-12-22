// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LightingActions.h"

#include "Catalog.h"
#include "Project.h"
#include "Scene.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/PropertyCmd.h"
#include "command/type/ScenePropertyCmd.h"
#include "command/type/SetAssetMetaCmd.h"
#include "lighting/BakedLightingData.h"
#include "lighting/LightBakeCollector.h"
#include "model/ModelSettingsEdit.h"
#include "util/FileUtils.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // a set_properties fix of one field of one entity's component (R50's fix.arguments)
    struct LaFieldFix {
        Entity entity = NULL_ENTITY;
        ComponentType component = ComponentType::Transform;
        std::string property;
        mcp::Json value;
    };

    bool laFieldFix(const Scene* scene, const LightBakeFinding& finding, LaFieldFix& out){
        if (!scene || finding.fix.tool != "set_properties") return false;
        const mcp::Json& arguments = finding.fix.arguments;
        if (!arguments.is_object() || !arguments.contains("entity") || !arguments["entity"].is_number_integer()) return false;
        const mcp::Json values = arguments.value("values", mcp::Json());
        if (!values.is_object() || values.size() != 1) return false;
        const mcp::Json& fields = values.begin().value();
        if (!fields.is_object() || fields.size() != 1) return false;
        out.entity = arguments["entity"].get<Entity>();
        if (!scene->isEntityCreated(out.entity)) return false;
        try {
            out.component = Catalog::getComponentType(values.begin().key());
        } catch (const std::invalid_argument&) {
            return false;
        }
        out.property = fields.begin().key();
        out.value = fields.begin().value();
        const PropertyData property = Catalog::findProperty(const_cast<Scene*>(scene), out.entity, out.component, out.property);
        if (!property.ref) return false;
        switch (property.type){
            case PropertyType::Bool: return out.value.is_boolean();
            case PropertyType::Float: return out.value.is_number();
            case PropertyType::Int: return out.value.is_number_integer();
            case PropertyType::UInt: return out.value.is_number_unsigned();
            default: return false;
        }
    }

    // a bake_lighting fix that only changes one setting (R66: the setting is the step, the bake is
    // Generate Lighting's)
    bool laSettingFix(const LightBakeFinding& finding, std::string& property, double& value){
        if (finding.fix.tool != "bake_lighting") return false;
        const mcp::Json& arguments = finding.fix.arguments;
        if (!arguments.is_object() || arguments.size() != 1 || !arguments.contains("settings")) return false;
        const mcp::Json& settings = arguments["settings"];
        if (!settings.is_object() || settings.size() != 1 || !settings.begin().value().is_number()) return false;
        property = "bake_" + settings.begin().key();
        value = settings.begin().value().get<double>();
        return bakedlighting::settingProblem(property, value).empty();
    }

    bool laModelFix(const LightBakeFinding& finding){
        return finding.fix.tool == "set_model_import_settings" &&
               (finding.code == "mesh_missing_lightmap_uv" || finding.code == "mesh_uv_overlap");
    }

    // the control's own name: "Mesh > Lighting > Scale In Lightmap, then Generate Lighting" -> "Scale In Lightmap"
    std::string laControlName(const std::string& control){
        std::string name = control;
        const size_t last = name.rfind(" > ");
        if (last != std::string::npos) name = name.substr(last + 3);
        for (const char* cut : {", then", " ("}){
            const size_t at = name.find(cut);
            if (at != std::string::npos) name.resize(at);
        }
        return name;
    }

    std::string laNumber(double value){
        char text[32];
        std::snprintf(text, sizeof(text), "%g", value);
        return text;
    }

    void laFail(std::string* error, const std::string& why){
        if (error) *error = why;
    }

}

std::string lightingui::staleReasonText(uint32_t reasons, float movedBy){
    std::string text;
    auto add = [&](const std::string& part){ text += (text.empty() ? "" : ", ") + part; };
    if (reasons & LIGHT_STALE_LIGHT_MOVED){
        char moved[48];
        std::snprintf(moved, sizeof(moved), movedBy >= 0.1f ? "moved %.1f m since the bake" : "moved %.2f m since the bake", movedBy);
        add(moved);
    }
    if (reasons & LIGHT_STALE_LIGHT_ROTATED) add("turned since the bake");
    if (reasons & LIGHT_STALE_LIGHT_RANGE) add("its Range grew");
    if (reasons & LIGHT_STALE_LIGHT_SOURCE_RADIUS) add("its shadow softness changed");
    if (reasons & LIGHT_STALE_LIGHT_BOUNCE) add("Bake Bounce changed");
    if (reasons & LIGHT_STALE_MESH_MOVED) add("a mesh it reaches moved");
    if (reasons & LIGHT_STALE_MESH_CHANGED) add("a mesh it reaches changed");
    if (reasons & LIGHT_STALE_MESH_ADDED) add("a mesh was added in its range");
    if (reasons & LIGHT_STALE_MESH_REMOVED) add("a mesh in its range was removed");
    if (reasons & LIGHT_STALE_SETTINGS_CHANGED) add("the bake settings changed");
    return text;
}

std::string lightingui::lightStatusText(const LightBakeLightStatus* status){
    if (!status) return "Not baked";
    switch (status->state){
        case LightBakeState::BAKED: return "Baked";
        case LightBakeState::OVERFLOWED: return "No free shadow mask channel";
        case LightBakeState::STALE: {
            const std::string why = staleReasonText(status->reasons, status->movedBy);
            return why.empty() ? "Needs a bake" : "Needs a bake: " + why;
        }
        case LightBakeState::NONE:
        case LightBakeState::NOT_BAKED: break;
    }
    return "Not baked";
}

const std::vector<lightingui::BakeSettingRow>& lightingui::bakeSettingRows(){
    static const std::vector<BakeSettingRow> rows = {
        {"bake_texels_per_meter", "Texels Per Meter", "Lightmap texels per metre of receiver surface (1 to 256), times each mesh's Scale In "
                                                       "Lightmap: sharper baked shadows, more memory.", true},
        {"bake_max_atlas_size", "Max Atlas Size", "The size of each atlas page in texels; receivers that do not fit go to more pages.", false},
        {"bake_mask_channels", "Mask Channels", "How many Mixed lights may overlap at one place. A light that finds none free draws as a "
                                                "Realtime light (channel_overflow).", false},
        {"bake_bounce_channels", "Bounce Channels", "How many bounce lights may overlap at one place; 0 bakes no bounce light.", false},
        {"bake_bounce_samples", "Bounce Samples", "Rays per texel of the bounce gather (16 to 256): smoother bounce light, longer final "
                                                  "bakes.", false},
        {"bake_depth_tile_size", "Depth Tile Size", "Texels a side of each light's depth tile, the shadows moving objects take from it.", false},
        // docs/specs/baked-probes-and-indirect.md R47
        {"bake_indirect", "Baked Indirect", "Bake the light of the sky and of emissive materials (Emission > Global Illumination: Baked), "
                                            "bounced in colour off the contributors, into the receivers: interiors darken, colour bleeds.",
         false, 0.0f, 0.0f, true, nullptr, "Baked Indirect"},
        {"bake_indirect_bounces", "Indirect Bounces", "How many times the indirect light reflects off surfaces (0 to 4).", false, 0.0f, 4.0f},
        {"bake_sky_samples", "Sky Samples", "Paths a gather point and a probe trace (16 to 1024): smoother indirect light, longer bakes.",
         false, 16.0f, 1024.0f},
        {"bake_indirect_resolution", "Indirect Resolution", "Gather points a metre of the indirect light (0.5 to 32), smoothed between them.",
         true, 0.5f, 32.0f},
        {"bake_light_probes", "Light Probes", "Off; Groups: probes in the Light Probe Groups only; Auto: a sparse grid over the scene too. "
                                              "Moving meshes take their ambient from them.",
         false, 0.0f, 0.0f, false, "Off\0Groups\0Auto\0", "Light Probes"},
        {"bake_probe_spacing", "Probe Spacing", "Metres between the automatic grid's probes (0.5 to 16).", true, 0.5f, 16.0f},
        {"bake_max_probes", "Max Light Probes", "The most probes a bake places; the automatic grid spreads out to fit.", false, 64.0f, 16384.0f},
        {"bake_reflection_bounces", "Reflection Bounces", "Passes of the Baked Reflection Probes: from 2, reflective surfaces show the "
                                                          "previous pass's probes (1 to 3).",
         false, 1.0f, 3.0f, false, nullptr, "Reflection Probes"},
    };
    return rows;
}

std::vector<int> lightingui::allowedSettingValues(const std::string& property){
    std::vector<int> values;
    if (property == "bake_texels_per_meter" || property == "bake_bounce_samples") return values;
    // docs/specs/baked-probes-and-indirect.md R47: ranges, a checkbox and a named setting
    for (const BakeSettingRow& row : bakeSettingRows()){
        if (property == row.property && (row.maximum > row.minimum || row.isBool || row.names)) return values;
    }
    // every candidate settingProblem takes: counts in steps of 4 and the powers of two
    for (int value = 0; value <= 8192; value = value < 16 ? value + 4 : value * 2){
        if (bakedlighting::settingProblem(property, value).empty()) values.push_back(value);
    }
    return values;
}

double lightingui::bakeSetting(const Project* project, uint32_t sceneId, const std::string& property){
    const SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    const Scene* scene = sceneProject ? sceneProject->scene : nullptr;
    if (!scene) return 0.0;
    if (property == "bake_texels_per_meter") return scene->getBakeTexelsPerMeter();
    if (property == "bake_max_atlas_size") return scene->getBakeMaxAtlasSize();
    if (property == "bake_mask_channels") return scene->getBakeMaskChannels();
    if (property == "bake_bounce_channels") return scene->getBakeBounceChannels();
    if (property == "bake_bounce_samples") return scene->getBakeBounceSamples();
    if (property == "bake_depth_tile_size") return scene->getBakeDepthTileSize();
    if (property == "bake_indirect") return scene->getBakeIndirect() ? 1.0 : 0.0;
    if (property == "bake_indirect_bounces") return scene->getBakeIndirectBounces();
    if (property == "bake_sky_samples") return scene->getBakeSkySamples();
    if (property == "bake_indirect_resolution") return scene->getBakeIndirectResolution();
    if (property == "bake_light_probes") return scene->getBakeLightProbes();
    if (property == "bake_probe_spacing") return scene->getBakeProbeSpacing();
    if (property == "bake_max_probes") return scene->getBakeMaxProbes();
    if (property == "bake_reflection_bounces") return scene->getBakeReflectionBounces();
    return 0.0;
}

bool lightingui::setBakeSetting(Project* project, uint32_t sceneId, const std::string& property, double value, std::string* error){
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene){
        laFail(error, "The scene is not open.");
        return false;
    }
    const std::string problem = bakedlighting::settingProblem(property, value);
    if (!problem.empty()){
        laFail(error, property + " takes " + problem + ".");
        return false;
    }
    if (bakeSetting(project, sceneId, property) == value) return true;
    const bool floatSetting = property == "bake_texels_per_meter" || property == "bake_indirect_resolution" || property == "bake_probe_spacing";
    Command* command = floatSetting
        ? static_cast<Command*>(new ScenePropertyCmd<float>(project, sceneId, property, (float)value))
        : property == "bake_indirect"
        ? static_cast<Command*>(new ScenePropertyCmd<bool>(project, sceneId, property, value != 0.0))
        : static_cast<Command*>(new ScenePropertyCmd<int>(project, sceneId, property, (int)std::lround(value)));
    if (!CommandHandle::get(sceneId)->addCommandNoMerge(command)){
        laFail(error, "The setting could not be changed.");
        return false;
    }
    return true;
}

std::string lightingui::fixLabel(const Project* project, uint32_t sceneId, const LightBakeFinding& finding){
    const SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    const Scene* scene = sceneProject ? sceneProject->scene : nullptr;
    LaFieldFix field;
    if (laFieldFix(scene, finding, field)){
        const std::string name = laControlName(finding.fix.control);
        if (field.value.is_boolean()) return std::string(field.value.get<bool>() ? "Turn on " : "Turn off ") + name;
        return "Set " + name + " to " + laNumber(field.value.get<double>());
    }
    std::string property;
    double value = 0.0;
    if (laSettingFix(finding, property, value)){
        for (const BakeSettingRow& row : bakeSettingRows()){
            if (property == row.property) return std::string("Set ") + row.label + " to " + laNumber(value);
        }
        return "";
    }
    if (laModelFix(finding) && scene && finding.entity != NULL_ENTITY){
        const std::string model = lightmapUvModel(project, sceneId, finding.entity);
        if (!model.empty()) return "Turn on Generate Lightmap UVs of " + std::filesystem::path(FileUtils::pathFromUtf8(model)).filename().string();
    }
    return "";
}

bool lightingui::applyFix(Project* project, uint32_t sceneId, const LightBakeFinding& finding, std::string* error){
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    Scene* scene = sceneProject ? sceneProject->scene : nullptr;
    if (!scene){
        laFail(error, "The scene is not open.");
        return false;
    }
    LaFieldFix field;
    if (laFieldFix(scene, finding, field)){
        const PropertyData property = Catalog::findProperty(scene, field.entity, field.component, field.property);
        Command* command = nullptr;
        switch (property.type){
            case PropertyType::Bool:
                command = new PropertyCmd<bool>(project, sceneId, field.entity, field.component, field.property, field.value.get<bool>());
                break;
            case PropertyType::Float:
                command = new PropertyCmd<float>(project, sceneId, field.entity, field.component, field.property, field.value.get<float>());
                break;
            case PropertyType::Int:
                command = new PropertyCmd<int>(project, sceneId, field.entity, field.component, field.property, field.value.get<int>());
                break;
            case PropertyType::UInt:
                command = new PropertyCmd<unsigned int>(project, sceneId, field.entity, field.component, field.property,
                                                        field.value.get<unsigned int>());
                break;
            default:
                break;
        }
        if (!command || !CommandHandle::get(sceneId)->addCommandNoMerge(command)){
            laFail(error, finding.fix.control + " could not be changed.");
            return false;
        }
        return true;
    }
    std::string setting;
    double value = 0.0;
    if (laSettingFix(finding, setting, value)) return setBakeSetting(project, sceneId, setting, value, error);
    if (laModelFix(finding) && finding.entity != NULL_ENTITY){
        const std::string model = lightmapUvModel(project, sceneId, finding.entity);
        if (!model.empty()) return generateLightmapUvs(project, model, error);
    }
    laFail(error, "This finding has no one-step fix: " + finding.fix.control + ".");
    return false;
}

std::string lightingui::lightmapUvModel(const Project* project, uint32_t sceneId, Entity mesh){
    const SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene || !sceneProject->scene->isEntityCreated(mesh)) return "";
    return LightBakeCollector::modelOf(*sceneProject->scene, mesh, *project);
}

bool lightingui::generateLightmapUvs(Project* project, const std::string& model, std::string* error){
    if (!project || model.empty()){
        laFail(error, "The mesh comes from no model file.");
        return false;
    }
    const std::filesystem::path absolute = project->getAssetsPath() / FileUtils::pathFromUtf8(model);
    ModelSettingsEdit edit;
    edit.set.push_back({"generateLightmapUvs", YAML::Node(true)});
    YAML::Node section;
    std::string why;
    if (!editModelSection(SetAssetMetaCmd::read(absolute, ModelImportSettings::metaKey), edit, section, why)){
        laFail(error, model + ": " + why);
        return false;
    }
    std::vector<std::string> changed;
    if (!writeModelSections(*project, {model}, {section}, "Generate Lightmap UVs", changed, why)){
        laFail(error, "Nothing was written: " + why + ".");
        return false;
    }
    if (changed.empty()){
        laFail(error, "Generate Lightmap UVs is already on for " + model + ": its cook gives the mesh its set.");
        return false;
    }
    return true;
}

bool lightingui::startBake(Project* project, uint32_t sceneId, LightBakeRunMode mode, LightBakeQuality quality){
    LightBakeEditor::StartOptions options;
    options.mode = mode;
    options.quality = quality;
    return LightBakeEditor::get().start(project, sceneId, options);
}

bool lightingui::startReflectionBake(Project* project, uint32_t sceneId){
    LightBakeEditor::StartOptions options;
    options.mode = LightBakeRunMode::DIRTY;
    options.reflectionProbesOnly = true;
    return LightBakeEditor::get().start(project, sceneId, options);
}

const char* lightingui::bakePhaseLabel(LightBakePhase phase){
    switch (phase){
        case LightBakePhase::COLLECT: return "Collecting the scene";
        case LightBakePhase::PACK: return "Packing the atlas";
        case LightBakePhase::DIRECT: return "Direct light";
        case LightBakePhase::DEPTH_TILES: return "Depth tiles";
        case LightBakePhase::BOUNCE: return "Bounce light";
        case LightBakePhase::WRITE: return "Writing";
        case LightBakePhase::INDIRECT: return "Indirect light";
        case LightBakePhase::PROBES: return "Light probes";
        case LightBakePhase::REFLECTION_PROBES: return "Reflection probes";
    }
    return "";
}
