// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VisualEffectInspector.h"

#include "App.h"
#include "Backend.h"
#include "Project.h"
#include "Theme.h"
#include "VfxScenePathTool.h"
#include "animation/PreviewOwner.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "component/VisualEffectComponent.h"
#include "external/IconsFontAwesome6.h"
#include "subsystem/VfxSystem.h"
#include "vfx/VisualEffectDocument.h"
#include "vfx/VisualEffectOverrides.h"
#include "widget/ColorField.h"
#include "widget/ColorPickerWindow.h"
#include "widget/GradientField.h"

#include "imgui.h"

#include <algorithm>
#include <string>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // the test strip's PreviewOwner key: one strip plays at a time
    const char vfxInspectorStripOwner = 0;

    // an override entry made from the document's default (what the checkbox adds)
    VisualEffectOverride vfxDefaultOverride(const std::string& name, const vfx::Exposed& exposed){
        VisualEffectOverride entry;
        entry.name = name;
        entry.type = vfx::exposedTypeKey(exposed.type);
        entry.value = exposed.defaultFloat;
        entry.color = exposed.defaultColor;
        entry.gradient = exposed.defaultGradient;
        return entry;
    }

    void vfxSetOverrides(Project* project, SceneProject* sceneProject, Entity entity, std::vector<VisualEffectOverride> next){
        Command* cmd = new PropertyCmd<std::vector<VisualEffectOverride>>(project, sceneProject->id, entity, ComponentType::VisualEffectComponent,
                                                                         "overrides", std::move(next));
        CommandHandle::get(sceneProject->id)->addCommandNoMerge(cmd);
    }

    void vfxDrawParameters(Project* project, SceneProject* sceneProject, Entity entity, const VisualEffectComponent& component,
                           const vfx::VfxDocument& doc){
        if (doc.exposed.empty()) return;
        const std::string header = "Parameters (" + std::to_string(doc.exposed.size()) + ")";
        if (!ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;
        const ComponentType cpType = ComponentType::VisualEffectComponent;
        for (const auto& item : doc.exposed){
            const std::string& name = item.id;
            const vfx::Exposed& exposed = item.value;
            if (!exposed.unknownType.empty()) continue;
            const VisualEffectOverride* entry = findVisualEffectOverride(component, name);
            const bool overridden = entry && entry->type == vfx::exposedTypeKey(exposed.type);
            const VisualEffectOverride shown = overridden ? *entry : vfxDefaultOverride(name, exposed);
            const std::string id = "##vfx_param_" + name;
            bool checked = overridden;
            if (ImGui::Checkbox((id + "_on").c_str(), &checked)){
                std::vector<VisualEffectOverride> next = component.overrides;
                next.erase(std::remove_if(next.begin(), next.end(), [&](const VisualEffectOverride& o){ return o.name == name; }), next.end());
                if (checked) next.push_back(shown);
                vfxSetOverrides(project, sceneProject, entity, std::move(next));
            }
            ImGui::SetItemTooltip("Override %s on this GameObject; off resets it to the effect's value", name.c_str());
            ImGui::SameLine();
            ImGui::BeginDisabled(!overridden);
            ImGui::SetNextItemWidth(-1.0f);
            const std::string property = std::string(VISUAL_EFFECT_OVERRIDES_PREFIX) + name;
            if (exposed.type == vfx::ExposedType::Float){
                float v = shown.value;
                const bool ranged = exposed.max > exposed.min;
                const bool changed = ranged ? ImGui::SliderFloat((name + id).c_str(), &v, exposed.min, exposed.max)
                                            : ImGui::DragFloat((name + id).c_str(), &v, 0.01f);
                if (changed && overridden){
                    Command* cmd = new PropertyCmd<float>(project, sceneProject->id, entity, cpType, property, v);
                    CommandHandle::get(sceneProject->id)->addCommand(cmd);
                }
            }else if (exposed.type == vfx::ExposedType::Color){
                Vector4 rgba = shown.color;
                ui::ColorFieldOptions options;
                options.label = name.c_str();
                const ui::EditPhase phase = ui::colorField((name + id).c_str(), rgba, options);
                if (phase == ui::EditPhase::Begin && overridden){
                    ui::ColorPickerWindow::beginEdit(CommandHandle::get(sceneProject->id), name.c_str());
                }else if (phase == ui::EditPhase::Changing && overridden){
                    Command* cmd = new PropertyCmd<Vector4>(project, sceneProject->id, entity, cpType, property, rgba);
                    CommandHandle::get(sceneProject->id)->addCommand(cmd);
                }
            }else{
                Gradient gradient = shown.gradient;
                ui::GradientFieldOptions options;
                options.label = name.c_str();
                if (ui::gradientField((name + id).c_str(), gradient, options) == ui::EditPhase::Changing && overridden){
                    Command* cmd = new PropertyCmd<Gradient>(project, sceneProject->id, entity, cpType, property, gradient);
                    CommandHandle::get(sceneProject->id)->addCommand(cmd);
                }
            }
            ImGui::EndDisabled();
        }
        // entries the effect no longer exposes are kept, named, and removable
        for (const VisualEffectOverride& entry : component.overrides){
            const vfx::Exposed* exposed = doc.exposed.find(entry.name);
            if (exposed && entry.type == vfx::exposedTypeKey(exposed->type)) continue;
            ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " The effect has no %s parameter '%s'",
                               entry.type.c_str(), entry.name.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(("Remove##vfx_missing_" + entry.name).c_str())){
                std::vector<VisualEffectOverride> next = component.overrides;
                next.erase(std::remove_if(next.begin(), next.end(), [&](const VisualEffectOverride& o){ return o.name == entry.name; }), next.end());
                vfxSetOverrides(project, sceneProject, entity, std::move(next));
                break;
            }
        }
        ImGui::TreePop();
    }

    // a binding per path of the effect: the reflected Path Bindings list edits it, this adds one
    void vfxDrawPathShortcuts(Project* project, SceneProject* sceneProject, Entity entity, const VisualEffectComponent& component,
                              const vfx::VfxDocument& doc){
        bool any = false;
        for (const auto& path : doc.paths){
            const bool bound = std::any_of(component.paths.begin(), component.paths.end(),
                                           [&](const VisualEffectPathBinding& b){ return b.path == path.id; });
            if (bound) continue;
            if (!any) ImGui::TextDisabled("Bind a path:");
            any = true;
            ImGui::SameLine();
            if (ImGui::SmallButton((path.id + "##vfx_bind").c_str())){
                std::vector<VisualEffectPathBinding> next = component.paths;
                VisualEffectPathBinding binding;
                binding.path = path.id;
                binding.mode = VisualEffectPathMode::Endpoints;
                next.push_back(binding);
                Command* cmd = new PropertyCmd<std::vector<VisualEffectPathBinding>>(project, sceneProject->id, entity,
                                                                                    ComponentType::VisualEffectComponent, "paths", std::move(next));
                CommandHandle::get(sceneProject->id)->addCommandNoMerge(cmd);
            }
            ImGui::SetItemTooltip("Add a binding of path '%s': two points it lands on, or a Spline it follows", path.id.c_str());
        }
    }

    void vfxDrawTestStrip(SceneProject* sceneProject, Entity entity){
        std::shared_ptr<VfxSystem> system = sceneProject->scene ? sceneProject->scene->findSystem<VfxSystem>() : nullptr;
        if (!system) return;
        const bool previewing = system->isPreviewing(entity);
        if (ImGui::Button(previewing ? ICON_FA_ROTATE_RIGHT " Replay##vfx_strip" : ICON_FA_PLAY " Play##vfx_strip")){
            Scene* scene = sceneProject->scene;
            std::weak_ptr<char> lifetime = scene->getLifetime();
            PreviewOwner::acquireFor(&vfxInspectorStripOwner, sceneProject->id, entity, scene, "Visual Effect", [scene, lifetime, entity](){
                if (lifetime.expired()) return;
                if (std::shared_ptr<VfxSystem> owner = scene->findSystem<VfxSystem>()) owner->previewStop(entity);
            });
            system->previewPlay(entity);
        }
        ImGui::SetItemTooltip("Plays the effect in the Scene view without entering Play");
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_STOP " Stop##vfx_strip")){
            system->previewStop(entity);
            PreviewOwner::releaseFor(&vfxInspectorStripOwner);
        }
        ImGui::SameLine();
        const float duration = (float)std::max(0.0, system->getDuration(entity));
        float time = (float)system->getTime(entity);
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::BeginDisabled(duration <= 0.0f);
        if (ImGui::SliderFloat("##vfx_strip_time", &time, 0.0f, std::max(duration, 0.001f), "%.2f s")){
            Scene* scene = sceneProject->scene;
            std::weak_ptr<char> lifetime = scene->getLifetime();
            PreviewOwner::acquireFor(&vfxInspectorStripOwner, sceneProject->id, entity, scene, "Visual Effect", [scene, lifetime, entity](){
                if (lifetime.expired()) return;
                if (std::shared_ptr<VfxSystem> owner = scene->findSystem<VfxSystem>()) owner->previewStop(entity);
            });
            system->previewSeek(entity, time);
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Scrubs the effect in the Scene view (nothing is saved)");
        // an idle editor draws on demand: the playing preview asks for the next frame
        if (system->isPreviewing(entity)) Backend::getApp().requestFrame();
    }

}

void vfxedit::drawVisualEffectInspector(Project* project, SceneProject* sceneProject, const std::vector<Entity>& entities){
    if (!project || !sceneProject || !sceneProject->scene || entities.size() != 1) return;
    const Entity entity = entities[0];
    const VisualEffectComponent* component = sceneProject->scene->findComponent<VisualEffectComponent>(entity);
    if (!component) return;
    if (component->effect.path.empty()){
        ImGui::TextDisabled("Pick a Visual Effect (.vfx), or drop one here from the Project window.");
        return;
    }
    std::string error;
    std::shared_ptr<VisualEffectDocument> document = VisualEffectDocuments::open(project, component->effect.path, &error);
    if (!document){
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " %s", error.c_str());
        return;
    }
    vfxDrawParameters(project, sceneProject, entity, *component, document->doc());
    vfxDrawPathShortcuts(project, sceneProject, entity, *component, document->doc());
    vfxedit::drawVfxPathTools(project, sceneProject, entity, document->doc());
    vfxDrawTestStrip(sceneProject, entity);
}
