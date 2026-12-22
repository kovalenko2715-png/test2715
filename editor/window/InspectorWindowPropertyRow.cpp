// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "InspectorWindowHelpers.h"

#include "Log.h"
#include "util/TextFit.h"
#include "pixelart/PixelArtAssign.h"
#include "component/CameraComponent.h"
#include "EditorModal.h"
#include "InspectorWindow.h"
#include "widget/ColorPickerWindow.h"
#include "widget/CurveField.h"
#include "widget/GradientField.h"
#include "util/NumericExpression.h"
#include "imgui_internal.h"
#include "util/Util.h"
#include "util/FileDialogs.h"
#include "util/FileUtils.h"
#include "util/EntityPayload.h"
#include "util/CameraTextureLink.h"
#include "util/FluidTextureLink.h"
#include "util/VideoTextureLink.h"
#include "component/VideoPlayerComponent.h"
#include "util/UIProbe.h"
#include "scenetool/ReferencePickTool.h"
#include "component/ScriptComponent.h"
#include "component/FluidSimulationComponent.h"
#include "external/IconsFontAwesome6.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "Backend.h"
#include "Theme.h"
#include "Widgets.h"
#include "Out.h"
#include "util/EntityLabels.h"
#include "util/TextureLabels.h"
#include "Catalog.h"
#include "Project.h"
#include "imgui.h"
#include "registry/TagManager.h"
#include "sprite/PivotPreset.h"
#include "util/Angle.h"
#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

using namespace jasperengine;

// Record (animation clips 9.R5): a row value as ClipRecordValue lays it out
static std::vector<float> vector3Value(const Vector3& value) {
    return {value.x, value.y, value.z};
}

static std::vector<float> rotationValue(const Quaternion& value) {
    std::vector<float> out(4);
    quaternionToXYZW(value, out.data());
    return out;
}

// Unity's mask field label: Nothing, Everything, the one layer's name, or Mixed...
static std::string layerMaskLabel(uint32_t mask){
    return editor::InspectorWindow::sceneLayerMaskLabel(mask);
}

namespace {

    using editor::NumericUnit;

    using editor::NumericFieldScope;

    using editor::NumericExpression;

    using editor::NumericContext;

    template<class Draw>
    bool numericField(NumericUnit unit, size_t objects, bool integer, Draw&& draw) {
        NumericFieldScope scope(unit, static_cast<int>(objects), integer);
        return draw();
    }

    using editor::NumericUnit;

    using editor::NumericFieldScope;

    using editor::NumericExpression;

    using editor::NumericContext;

    template<class Current>
    std::vector<double> perObjectValues(bool edited, const std::vector<Entity>& entities, Current&& current, NumericUnit unit, bool integer = false) {
        std::vector<double> out;
        const ImGuiID id = ImGui::GetItemID();
        auto& bases = editor::inspectorwindow::multiEditBases();
        if (ImGui::IsItemActivated() && entities.size() > 1) {
            std::vector<double> base;
            for (Entity entity : entities) base.push_back(static_cast<double>(current(entity)));
            bases[id] = std::move(base);
        }
        std::string text;
        if (edited && entities.size() > 1 && NumericExpression::takeMultiEdit(text)) {
            std::vector<double> currents;
            auto it = bases.find(id);
            if (it != bases.end() && it->second.size() == entities.size()) {
                currents = it->second;
            } else {
                for (Entity entity : entities) currents.push_back(static_cast<double>(current(entity)));
            }
            NumericContext context;
            context.unit = unit;
            context.integer = integer;
            if (!NumericExpression::evaluateForObjects(text, currents, context, out)) out.clear();
        }
        if (ImGui::IsItemDeactivated()) bases.erase(id);
        return out;
    }
}

void editor::InspectorWindow::propertyRowVector2(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold){
    Vector2* value = nullptr;
    bool difX = false;
    bool difY = false;
    std::map<Entity, Vector2> eValue;
    float* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<float*>(prop.def);
        eValue[entity] = *static_cast<Vector2*>(prop.ref);
        if (value){
            if (std::fabs(value->x - eValue[entity].x) > compThreshold)
                difX = true;
            if (std::fabs(value->y - eValue[entity].y) > compThreshold)
                difY = true;
        }
        value = &eValue[entity];
    }

    Vector2 newValue = *value;
    bool clampNonNegativeTilePosition = cpType == ComponentType::TilemapComponent
        && id.rfind("tiles[", 0) == 0
        && id.size() >= 9
        && id.compare(id.size() - 9, 9, ".position") == 0;

    bool defChanged = false;
    if (defArr){
        defChanged = compareVectorFloat((float*)&newValue, defArr, 2, compThreshold);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Vector2>(project, sceneProject->id, entity, cpType, id, static_cast<Vector2>(defArr), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    ImGui::BeginGroup();
    ImGui::PushMultiItemsWidths(2, ImGui::CalcItemWidth());

    // Define axis colors
    ImU32 axisColors[2] = {
        IM_COL32(220, 60, 60, 255),   // Red for X
        IM_COL32(60, 220, 60, 255)    // Green for Y
    };

    // Get draw list for drawing inside input fields
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    float colorBarWidth = 4.0f; // Width of the colored bar

    if (difX)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosX = ImGui::GetCursorScreenPos();

    const bool edited_x = numericField(settings.unit, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_x_"+id).c_str(), &(newValue.x), settings.stepSize, 0.0f, 0.0f, settings.format); });
    const std::vector<double> perObject_x = perObjectValues(edited_x, entities, [&](Entity e) { return eValue[e].x; }, settings.unit);
    if (edited_x){
        size_t objectIndex_x = 0;
        for (Entity& entity : entities){
            if (!perObject_x.empty()) newValue.x = static_cast<float>(perObject_x[objectIndex_x++]);
            Vector2 nextValue(newValue.x, eValue[entity].y);
            if (clampNonNegativeTilePosition){
                nextValue.x = std::max(0.0f, nextValue.x);
                nextValue.y = std::max(0.0f, nextValue.y);
            }
            cmd = new PropertyCmd<Vector2>(project, sceneProject->id, entity, cpType, id, nextValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }

    // Draw red bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosX.x + 2, inputPosX.y + 2);
        float inputHeightX = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosX.x + 2 + colorBarWidth, inputPosX.y + inputHeightX - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[0]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("X");
    }

    if (difX)
        ImGui::PopStyleColor();

    ImGui::SameLine();
    if (difY)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosY = ImGui::GetCursorScreenPos();

    const bool edited_y = numericField(settings.unit, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_y_"+id).c_str(), &(newValue.y), settings.stepSize, 0.0f, 0.0f, settings.format); });
    const std::vector<double> perObject_y = perObjectValues(edited_y, entities, [&](Entity e) { return eValue[e].y; }, settings.unit);
    if (edited_y){
        size_t objectIndex_y = 0;
        for (Entity& entity : entities){
            if (!perObject_y.empty()) newValue.y = static_cast<float>(perObject_y[objectIndex_y++]);
            Vector2 nextValue(eValue[entity].x, newValue.y);
            if (clampNonNegativeTilePosition){
                nextValue.x = std::max(0.0f, nextValue.x);
                nextValue.y = std::max(0.0f, nextValue.y);
            }
            cmd = new PropertyCmd<Vector2>(project, sceneProject->id, entity, cpType, id, nextValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }

    // Draw green bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosY.x + 2, inputPosY.y + 2);
        float inputHeightY = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosY.x + 2 + colorBarWidth, inputPosY.y + inputHeightY - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[1]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("Y");
    }

    if (difY)
        ImGui::PopStyleColor();

    ImGui::EndGroup();
}

void editor::InspectorWindow::propertyRowVector3(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold){
    Vector3* value = nullptr;
    bool difX = false;
    bool difY = false;
    bool difZ = false;
    std::map<Entity, Vector3> eValue;
    float* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<float*>(prop.def);
        eValue[entity] = *static_cast<Vector3*>(prop.ref);
        if (value){
            if (std::fabs(value->x - eValue[entity].x) > compThreshold)
                difX = true;
            if (std::fabs(value->y - eValue[entity].y) > compThreshold)
                difY = true;
            if (std::fabs(value->z - eValue[entity].z) > compThreshold)
                difZ = true;
        }
        value = &eValue[entity];
    }

    Vector3 newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = compareVectorFloat((float*)&newValue, defArr, 3, compThreshold);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        // Record keys a claimed Transform channel instead (animation clips 9.R5)
        if (!recordRowEdit(sceneProject, cpType, id, entities, [&](Entity entity){ (void)entity; return vector3Value(static_cast<Vector3>(defArr)); })){
            for (Entity& entity : entities){
                cmd = new PropertyCmd<Vector3>(project, sceneProject->id, entity, cpType, id, static_cast<Vector3>(defArr), settings.onValueChanged);
                submitRowCommand(sceneProject, cpType, id);
                finishProperty = true;
            }
        }
        finishProperty = true;
    }

    ImGui::BeginGroup();

    float min = 0.0f;
    float max = 0.0f;
    if (type == RowPropertyType::Direction){
        min = -1.0f;
        max = 1.0f;

        Texture dirTexRender = getDirectionPreview(newValue, id);
        float thumbSize = ImGui::GetFrameHeight() * 3;
        ImU32 border_col = IM_COL32(128, 128, 128, 255); // Gray border

        drawImageWithBorderAndRounding(&dirTexRender, ImVec2(thumbSize, thumbSize), 4.0f, border_col);

        static bool draggingDirection = false;

        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            draggingDirection = true;

            ImVec2 mouseDelta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);

            float sensitivity = 1.5f;

            float yawAngle = mouseDelta.x * sensitivity;   // Horizontal movement -> roll (around Y)
            float pitchAngle = -mouseDelta.y * sensitivity; // Vertical movement -> pitch (around X)

            Quaternion rollRotation(yawAngle, Vector3(0, 0, 1));     // Roll around world Z-axis
            Quaternion pitchRotation(pitchAngle, Vector3(1, 0, 0)); // Pitch around X-axis
            // Combine rotations (order matters: apply roll first, then pitch)
            Vector3 newDirection =  rollRotation * pitchRotation * newValue;

            // Apply to all entities
            for (Entity& entity : entities) {
                cmd = new PropertyCmd<Vector3>(project, sceneProject->id, entity, cpType, id, newDirection, settings.onValueChanged);
                submitRowCommand(sceneProject, cpType, id);
            }

            newValue = newDirection;
            ImGui::ResetMouseDragDelta(ImGuiMouseButton_Left);
        }

        if (draggingDirection && ImGui::IsMouseReleased(ImGuiMouseButton_Left)){
            finishProperty = true;
        }
    }

    ImGui::SetNextItemWidth(settings.secondColSize);

    ImGui::PushMultiItemsWidths(3, ImGui::CalcItemWidth());

    // Define axis colors
    ImU32 axisColors[3] = {
        IM_COL32(220, 60, 60, 255),   // Red for X
        IM_COL32(60, 220, 60, 255),   // Green for Y
        IM_COL32(60, 60, 220, 255)    // Blue for Z
    };

    // Get draw list for drawing inside input fields
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    float colorBarWidth = 4.0f; // Width of the colored bar

    if (difX)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosX = ImGui::GetCursorScreenPos();

    const bool edited_x = numericField(settings.unit, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_x_"+id).c_str(), &(newValue.x), settings.stepSize, min, max, settings.format); });
    const std::vector<double> perObject_x = perObjectValues(edited_x, entities, [&](Entity e) { return eValue[e].x; }, settings.unit);
    if (edited_x){
        // each object's value: the field's, or its own result of a per-object expression
        std::map<Entity, float> value_x;
        for (size_t objectIndex = 0; objectIndex < entities.size(); objectIndex++){
            value_x[entities[objectIndex]] = perObject_x.empty() ? newValue.x : static_cast<float>(perObject_x[objectIndex]);
        }
        // Record keys a claimed Transform channel instead (animation clips 9.R5)
        if (!recordRowEdit(sceneProject, cpType, id, entities, [&](Entity entity){ return vector3Value(Vector3(value_x[entity], eValue[entity].y, eValue[entity].z)); })){
            for (Entity& entity : entities){
                auto* rowCmd = new PropertyCmd<Vector3>(project, sceneProject->id, entity, cpType, id, Vector3(value_x[entity], eValue[entity].y, eValue[entity].z), settings.onValueChanged);
                rowCmd->setShownComponents(0b110);   // y and z as shown: x is the edit
                cmd = rowCmd;
                submitRowCommand(sceneProject, cpType, id);
            }
        }
    }

    // Draw red bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosX.x + 2, inputPosX.y + 2);
        float inputHeightX = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosX.x + 2 + colorBarWidth, inputPosX.y + inputHeightX - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[0]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("X");
    }

    if (difX)
        ImGui::PopStyleColor();

    ImGui::SameLine();
    if (difY)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosY = ImGui::GetCursorScreenPos();

    const bool edited_y = numericField(settings.unit, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_y_"+id).c_str(), &(newValue.y), settings.stepSize, min, max, settings.format); });
    const std::vector<double> perObject_y = perObjectValues(edited_y, entities, [&](Entity e) { return eValue[e].y; }, settings.unit);
    if (edited_y){
        // each object's value: the field's, or its own result of a per-object expression
        std::map<Entity, float> value_y;
        for (size_t objectIndex = 0; objectIndex < entities.size(); objectIndex++){
            value_y[entities[objectIndex]] = perObject_y.empty() ? newValue.y : static_cast<float>(perObject_y[objectIndex]);
        }
        // Record keys a claimed Transform channel instead (animation clips 9.R5)
        if (!recordRowEdit(sceneProject, cpType, id, entities, [&](Entity entity){ return vector3Value(Vector3(eValue[entity].x, value_y[entity], eValue[entity].z)); })){
            for (Entity& entity : entities){
                auto* rowCmd = new PropertyCmd<Vector3>(project, sceneProject->id, entity, cpType, id, Vector3(eValue[entity].x, value_y[entity], eValue[entity].z), settings.onValueChanged);
                rowCmd->setShownComponents(0b101);   // x and z as shown: y is the edit
                cmd = rowCmd;
                submitRowCommand(sceneProject, cpType, id);
            }
        }
    }

    // Draw green bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosY.x + 2, inputPosY.y + 2);
        float inputHeightY = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosY.x + 2 + colorBarWidth, inputPosY.y + inputHeightY - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[1]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("Y");
    }

    if (difY)
        ImGui::PopStyleColor();

    ImGui::SameLine();
    if (difZ)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosZ = ImGui::GetCursorScreenPos();

    const bool edited_z = numericField(settings.unit, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_z_"+id).c_str(), &(newValue.z), settings.stepSize, min, max, settings.format); });
    const std::vector<double> perObject_z = perObjectValues(edited_z, entities, [&](Entity e) { return eValue[e].z; }, settings.unit);
    if (edited_z){
        // each object's value: the field's, or its own result of a per-object expression
        std::map<Entity, float> value_z;
        for (size_t objectIndex = 0; objectIndex < entities.size(); objectIndex++){
            value_z[entities[objectIndex]] = perObject_z.empty() ? newValue.z : static_cast<float>(perObject_z[objectIndex]);
        }
        // Record keys a claimed Transform channel instead (animation clips 9.R5)
        if (!recordRowEdit(sceneProject, cpType, id, entities, [&](Entity entity){ return vector3Value(Vector3(eValue[entity].x, eValue[entity].y, value_z[entity])); })){
            for (Entity& entity : entities){
                auto* rowCmd = new PropertyCmd<Vector3>(project, sceneProject->id, entity, cpType, id, Vector3(eValue[entity].x, eValue[entity].y, value_z[entity]), settings.onValueChanged);
                rowCmd->setShownComponents(0b011);   // x and y as shown: z is the edit
                cmd = rowCmd;
                submitRowCommand(sceneProject, cpType, id);
            }
        }
    }

    // Draw blue bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosZ.x + 2, inputPosZ.y + 2);
        float inputHeightZ = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosZ.x + 2 + colorBarWidth, inputPosZ.y + inputHeightZ - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[2]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("Z");
    }

    if (difZ)
        ImGui::PopStyleColor();

    ImGui::EndGroup();
}

void editor::InspectorWindow::propertyRowVector4(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold){
    Vector4* value = nullptr;
    bool difX = false;
    bool difY = false;
    bool difZ = false;
    bool difW = false;
    std::map<Entity, Vector4> eValue;
    float* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<float*>(prop.def);
        eValue[entity] = *static_cast<Vector4*>(prop.ref);
        if (value){
            if (std::fabs(value->x - eValue[entity].x) > compThreshold)
                difX = true;
            if (std::fabs(value->y - eValue[entity].y) > compThreshold)
                difY = true;
            if (std::fabs(value->z - eValue[entity].z) > compThreshold)
                difZ = true;
            if (std::fabs(value->w - eValue[entity].w) > compThreshold)
                difW = true;
        }
        value = &eValue[entity];
    }

    Vector4 newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = compareVectorFloat((float*)&newValue, defArr, 4, compThreshold);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Vector4>(project, sceneProject->id, entity, cpType, id, static_cast<Vector4>(defArr), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    ImGui::BeginGroup();
    ImGui::PushMultiItemsWidths(4, ImGui::CalcItemWidth());

    // Define axis colors
    ImU32 axisColors[4] = {
        IM_COL32(220, 60, 60, 255),   // Red for X
        IM_COL32(60, 220, 60, 255),   // Green for Y
        IM_COL32(60, 60, 220, 255),   // Blue for Z
        IM_COL32(220, 220, 220, 255)  // White/Grey for W
    };

    // Get draw list for drawing inside input fields
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    float colorBarWidth = 4.0f; // Width of the colored bar

    if (difX)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosX = ImGui::GetCursorScreenPos();

    const bool edited_x = numericField(settings.unit, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_x_"+id).c_str(), &(newValue.x), settings.stepSize, 0.0f, 0.0f, settings.format); });
    const std::vector<double> perObject_x = perObjectValues(edited_x, entities, [&](Entity e) { return eValue[e].x; }, settings.unit);
    if (edited_x){
        size_t objectIndex_x = 0;
        for (Entity& entity : entities){
            if (!perObject_x.empty()) newValue.x = static_cast<float>(perObject_x[objectIndex_x++]);
            cmd = new PropertyCmd<Vector4>(project, sceneProject->id, entity, cpType, id, Vector4(newValue.x, eValue[entity].y, eValue[entity].z, eValue[entity].w), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }

    // Draw red bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosX.x + 2, inputPosX.y + 2);
        float inputHeightX = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosX.x + 2 + colorBarWidth, inputPosX.y + inputHeightX - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[0]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("X");
    }

    if (difX)
        ImGui::PopStyleColor();

    ImGui::SameLine();
    if (difY)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosY = ImGui::GetCursorScreenPos();

    const bool edited_y = numericField(settings.unit, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_y_"+id).c_str(), &(newValue.y), settings.stepSize, 0.0f, 0.0f, settings.format); });
    const std::vector<double> perObject_y = perObjectValues(edited_y, entities, [&](Entity e) { return eValue[e].y; }, settings.unit);
    if (edited_y){
        size_t objectIndex_y = 0;
        for (Entity& entity : entities){
            if (!perObject_y.empty()) newValue.y = static_cast<float>(perObject_y[objectIndex_y++]);
            cmd = new PropertyCmd<Vector4>(project, sceneProject->id, entity, cpType, id, Vector4(eValue[entity].x, newValue.y, eValue[entity].z, eValue[entity].w), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }

    // Draw green bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosY.x + 2, inputPosY.y + 2);
        float inputHeightY = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosY.x + 2 + colorBarWidth, inputPosY.y + inputHeightY - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[1]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("Y");
    }

    if (difY)
        ImGui::PopStyleColor();

    ImGui::SameLine();
    if (difZ)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosZ = ImGui::GetCursorScreenPos();

    const bool edited_z = numericField(settings.unit, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_z_"+id).c_str(), &(newValue.z), settings.stepSize, 0.0f, 0.0f, settings.format); });
    const std::vector<double> perObject_z = perObjectValues(edited_z, entities, [&](Entity e) { return eValue[e].z; }, settings.unit);
    if (edited_z){
        size_t objectIndex_z = 0;
        for (Entity& entity : entities){
            if (!perObject_z.empty()) newValue.z = static_cast<float>(perObject_z[objectIndex_z++]);
            cmd = new PropertyCmd<Vector4>(project, sceneProject->id, entity, cpType, id, Vector4(eValue[entity].x, eValue[entity].y, newValue.z, eValue[entity].w), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }

    // Draw blue bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosZ.x + 2, inputPosZ.y + 2);
        float inputHeightZ = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosZ.x + 2 + colorBarWidth, inputPosZ.y + inputHeightZ - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[2]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("Z");
    }

    if (difZ)
        ImGui::PopStyleColor();

    ImGui::SameLine();
    if (difW)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosW = ImGui::GetCursorScreenPos();

    const bool edited_w = numericField(settings.unit, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_w_"+id).c_str(), &(newValue.w), settings.stepSize, 0.0f, 0.0f, settings.format); });
    const std::vector<double> perObject_w = perObjectValues(edited_w, entities, [&](Entity e) { return eValue[e].w; }, settings.unit);
    if (edited_w){
        size_t objectIndex_w = 0;
        for (Entity& entity : entities){
            if (!perObject_w.empty()) newValue.w = static_cast<float>(perObject_w[objectIndex_w++]);
            cmd = new PropertyCmd<Vector4>(project, sceneProject->id, entity, cpType, id, Vector4(eValue[entity].x, eValue[entity].y, eValue[entity].z, newValue.w), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }

    // Draw white/grey bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosW.x + 2, inputPosW.y + 2);
        float inputHeightW = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosW.x + 2 + colorBarWidth, inputPosW.y + inputHeightW - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[3]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("W");
    }

    if (difW)
        ImGui::PopStyleColor();

    ImGui::EndGroup();
}

void editor::InspectorWindow::propertyRowQuat(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold, float zeroThreshold){
    RotationOrder order = RotationOrder::ZYX;
    auto rotationHintKey = [&](Entity entity) {
        return std::to_string(sceneProject->id) + ":" + std::to_string(entity) + ":" + std::to_string(static_cast<int>(cpType)) + ":" + id;
    };
    Vector3* value = nullptr;
    bool difX = false;
    bool difY = false;
    bool difZ = false;
    std::map<Entity, Vector3> eValue;
    Quaternion qValue;
    float* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<float*>(prop.def);
        qValue = *static_cast<Quaternion*>(prop.ref);
        // the angles last set here while they still make this rotation (#108)
        eValue[entity] = rotationHints.display(rotationHintKey(entity), qValue, getDisplayedEulerAngles(qValue, order, zeroThreshold));
        if (value){
            if (std::fabs(value->x - eValue[entity].x) > compThreshold)
                difX = true;
            if (std::fabs(value->y - eValue[entity].y) > compThreshold)
                difY = true;
            if (std::fabs(value->z - eValue[entity].z) > compThreshold)
                difZ = true;
        }
        value = &eValue[entity];
    }

    Vector3 newValue = *value;

    // an axis edit keeps the other two as shown: the angles are remembered with the rotation they make
    auto hintedRotation = [&](Entity entity, const Vector3& euler) {
        const Quaternion rotation(euler.x, euler.y, euler.z, order);
        rotationHints.remember(rotationHintKey(entity), rotation, euler);
        return rotation;
    };

    // using 'qValue' to compare quaternions
    bool defChanged = false;
    if (defArr){
        defChanged = compareVectorFloat((float*)&qValue, defArr, 4, compThreshold);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        // Record keys a claimed Transform channel instead (animation clips 9.R5)
        if (!recordRowEdit(sceneProject, cpType, id, entities, [&](Entity entity){ (void)entity; return rotationValue(static_cast<Quaternion>(defArr)); })){
            for (Entity& entity : entities){
                cmd = new PropertyCmd<Quaternion>(project, sceneProject->id, entity, cpType, id, static_cast<Quaternion>(defArr), settings.onValueChanged);
                submitRowCommand(sceneProject, cpType, id);
                finishProperty = true;
            }
        }
        finishProperty = true;
    }

    ImGui::BeginGroup();
    ImGui::PushMultiItemsWidths(3, ImGui::CalcItemWidth());

    // Define axis colors
    ImU32 axisColors[3] = {
        IM_COL32(220, 60, 60, 255),   // Red for X
        IM_COL32(60, 220, 60, 255),   // Green for Y
        IM_COL32(60, 60, 220, 255)    // Blue for Z
    };

    // Get draw list for drawing inside input fields
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    float colorBarWidth = 4.0f; // Width of the colored bar

    if (difX)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosX = ImGui::GetCursorScreenPos();

    const bool edited_x = numericField(NumericUnit::Degrees, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_x_"+id).c_str(), &(newValue.x), settings.stepSize, 0.0f, 0.0f, (std::string(settings.format) + "°").c_str()); });
    const std::vector<double> perObject_x = perObjectValues(edited_x, entities, [&](Entity e) { return eValue[e].x; }, NumericUnit::Degrees);
    if (edited_x){
        // each object's value: the field's, or its own result of a per-object expression
        std::map<Entity, float> value_x;
        for (size_t objectIndex = 0; objectIndex < entities.size(); objectIndex++){
            value_x[entities[objectIndex]] = perObject_x.empty() ? newValue.x : static_cast<float>(perObject_x[objectIndex]);
        }
        // Record keys a claimed Transform channel instead (animation clips 9.R5)
        if (!recordRowEdit(sceneProject, cpType, id, entities, [&](Entity entity){ return rotationValue(hintedRotation(entity, Vector3(value_x[entity], eValue[entity].y, eValue[entity].z))); })){
            for (Entity& entity : entities){
                cmd = new PropertyCmd<Quaternion>(project, sceneProject->id, entity, cpType, id, hintedRotation(entity, Vector3(value_x[entity], eValue[entity].y, eValue[entity].z)), settings.onValueChanged);
                submitRowCommand(sceneProject, cpType, id);
            }
        }
    }

    // Draw red bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosX.x + 2, inputPosX.y + 2);
        float inputHeightX = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosX.x + 2 + colorBarWidth, inputPosX.y + inputHeightX - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[0]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("X");
    }

    if (difX)
        ImGui::PopStyleColor();

    ImGui::SameLine();
    if (difY)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosY = ImGui::GetCursorScreenPos();

    const bool edited_y = numericField(NumericUnit::Degrees, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_y_"+id).c_str(), &(newValue.y), settings.stepSize, 0.0f, 0.0f, "%.2f°"); });
    const std::vector<double> perObject_y = perObjectValues(edited_y, entities, [&](Entity e) { return eValue[e].y; }, NumericUnit::Degrees);
    if (edited_y){
        // each object's value: the field's, or its own result of a per-object expression
        std::map<Entity, float> value_y;
        for (size_t objectIndex = 0; objectIndex < entities.size(); objectIndex++){
            value_y[entities[objectIndex]] = perObject_y.empty() ? newValue.y : static_cast<float>(perObject_y[objectIndex]);
        }
        // Record keys a claimed Transform channel instead (animation clips 9.R5)
        if (!recordRowEdit(sceneProject, cpType, id, entities, [&](Entity entity){ return rotationValue(hintedRotation(entity, Vector3(eValue[entity].x, value_y[entity], eValue[entity].z))); })){
            for (Entity& entity : entities){
                cmd = new PropertyCmd<Quaternion>(project, sceneProject->id, entity, cpType, id, hintedRotation(entity, Vector3(eValue[entity].x, value_y[entity], eValue[entity].z)), settings.onValueChanged);
                submitRowCommand(sceneProject, cpType, id);
            }
        }
    }

    // Draw green bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosY.x + 2, inputPosY.y + 2);
        float inputHeightY = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosY.x + 2 + colorBarWidth, inputPosY.y + inputHeightY - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[1]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("Y");
    }

    if (difY)
        ImGui::PopStyleColor();

    ImGui::SameLine();
    if (difZ)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Store cursor position before drawing the input
    ImVec2 inputPosZ = ImGui::GetCursorScreenPos();

    const bool edited_z = numericField(NumericUnit::Degrees, entities.size(), false, [&]() { return ImGui::DragFloat(("##input_z_"+id).c_str(), &(newValue.z), settings.stepSize, 0.0f, 0.0f, "%.2f°"); });
    const std::vector<double> perObject_z = perObjectValues(edited_z, entities, [&](Entity e) { return eValue[e].z; }, NumericUnit::Degrees);
    if (edited_z){
        // each object's value: the field's, or its own result of a per-object expression
        std::map<Entity, float> value_z;
        for (size_t objectIndex = 0; objectIndex < entities.size(); objectIndex++){
            value_z[entities[objectIndex]] = perObject_z.empty() ? newValue.z : static_cast<float>(perObject_z[objectIndex]);
        }
        // Record keys a claimed Transform channel instead (animation clips 9.R5)
        if (!recordRowEdit(sceneProject, cpType, id, entities, [&](Entity entity){ return rotationValue(hintedRotation(entity, Vector3(eValue[entity].x, eValue[entity].y, value_z[entity]))); })){
            for (Entity& entity : entities){
                cmd = new PropertyCmd<Quaternion>(project, sceneProject->id, entity, cpType, id, hintedRotation(entity, Vector3(eValue[entity].x, eValue[entity].y, value_z[entity])), settings.onValueChanged);
                submitRowCommand(sceneProject, cpType, id);
            }
        }
    }

    // Draw blue bar inside the input field
    if (settings.showColors) {
        ImVec2 barMin(inputPosZ.x + 2, inputPosZ.y + 2);
        float inputHeightZ = ImGui::GetItemRectSize().y;
        ImVec2 barMax(inputPosZ.x + 2 + colorBarWidth, inputPosZ.y + inputHeightZ - 2);
        drawList->AddRectFilled(
            barMin,
            barMax,
            axisColors[2]
        );
        if (ImGui::IsMouseHoveringRect(barMin, barMax))
            ImGui::SetTooltip("Z");
    }

    if (difZ)
        ImGui::PopStyleColor();

    ImGui::EndGroup();
}

void editor::InspectorWindow::propertyRowAsset(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    // an asset file reference (S04): its path, editable or dropped from the Project window,
    // kept by GUID; a missing asset shows red with its last path and stays until cleared
    AssetRef* value = nullptr;
    std::map<Entity, AssetRef> eValue;
    bool dif = false;
    AssetRef* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        if (prop.type != PropertyType::Asset || !prop.ref) continue;
        defArr = static_cast<AssetRef*>(prop.def);
        eValue[entity] = *static_cast<AssetRef*>(prop.ref);
        if (value && *value != eValue[entity])
            dif = true;
        value = &eValue[entity];
    }
    if (value){
        const AssetRef current = *value;
        if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defArr && current != *defArr, settings.child)){
            for (Entity& entity : entities){
                cmd = new PropertyCmd<AssetRef>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
                CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                finishProperty = true;
            }
        }
        bool missing = false;
        std::string tooltip;
        if (!dif && current.isSet() && project->getAssetDatabase().isOpen()){
            const std::string hint = project->assetHintToProjectPath(current.path, AssetPathBase::Assets);
            const AssetDatabase::Resolution found = project->getAssetDatabase().resolve(current.guid, hint, AssetType::Unknown, true);
            missing = !found.found();
            tooltip = missing ? "Missing (GUID " + (current.guid.isNull() ? std::string("none") : current.guid.str()) + ")\nLast path: " + current.path
                              : found.path + "\nGUID " + found.guid.str();
        }
        std::vector<char> buffer(current.path.begin(), current.path.end());
        buffer.resize(std::max((size_t)1024, current.path.size() + 256));
        buffer[current.path.size()] = '\0';
        if (missing)
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.35f, 0.35f, 1.0f));
        else if (dif)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        const bool edited = ImGui::InputText(("##input_asset_"+id).c_str(), buffer.data(), buffer.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        if (missing || dif)
            ImGui::PopStyleColor();
        if (!tooltip.empty())
            ImGui::SetItemTooltip("%s", tooltip.c_str());
        AssetRef assigned;
        bool assign = false;
        if (edited){
            assigned = project->makeAssetRef(std::string(buffer.data()), AssetPathBase::Assets);
            assign = true;
        }
        if (ImGui::BeginDragDropTarget()){
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")){
                std::vector<std::string> dropped = Util::getStringsFromPayload(payload);
                if (!dropped.empty() && project->isInsideAssetsPath(dropped[0])){
                    assigned = project->makeAssetRef(project->normalizeToAssetsRelative(dropped[0]).generic_string(), AssetPathBase::Assets);
                    assign = true;
                }
            }
            ImGui::EndDragDropTarget();
        }
        if (assign && settings.assetRefusal){
            for (Entity& entity : entities){
                const std::string refusal = settings.assetRefusal(entity, assigned);
                if (refusal.empty()) continue;
                Out::warning("%s: %s", label.c_str(), refusal.c_str());
                assign = false;
                break;
            }
        }
        if (assign){
            for (Entity& entity : entities){
                // #1020: a Sprite's first image given as its sheet makes it native and From Frame
                // (pixelart::firstSpriteImage, as a first texture does)
                const editor::pixelart::FirstSpriteImage first = cpType == ComponentType::SpriteComponent && id == "sheet"
                    ? editor::pixelart::firstSpriteImage(sceneProject->scene, entity, assigned.path)
                    : editor::pixelart::FirstSpriteImage();
                if (first.native) {
                    auto* multi = new editor::MultiPropertyCmd();
                    multi->addPropertyCmd<AssetRef>(project, sceneProject->id, entity, cpType, id, assigned, settings.onValueChanged);
                    multi->addPropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, "width", 0u);
                    multi->addPropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, "height", 0u);
                    if (first.framePivot)
                        multi->addPropertyCmd<PivotPreset>(project, sceneProject->id, entity, cpType, "pivotPreset", PivotPreset::FRAME);
                    cmd = multi;
                } else {
                    cmd = new PropertyCmd<AssetRef>(project, sceneProject->id, entity, cpType, id, assigned, settings.onValueChanged);
                }
                CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                finishProperty = true;
            }
        }
    }
}

void editor::InspectorWindow::propertyRowString(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    std::string* value = nullptr;
    std::map<Entity, std::string> eValue;
    bool dif = false;
    std::string* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        // a reference drawn as a text row edits its path (PropertyCmd<std::string> drops the GUID)
        if (prop.type == PropertyType::Asset) {
            defArr = prop.def ? &static_cast<AssetRef*>(prop.def)->path : nullptr;
            eValue[entity] = static_cast<AssetRef*>(prop.ref)->path;
        } else if (prop.type == PropertyType::Shader) {
            defArr = prop.def ? &static_cast<ShaderRef*>(prop.def)->path : nullptr;
            eValue[entity] = static_cast<ShaderRef*>(prop.ref)->path;
        } else {
            defArr = static_cast<std::string*>(prop.def);
            eValue[entity] = *static_cast<std::string*>(prop.ref);
        }
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    std::string newValue = *value;

    std::vector<char> buffer(newValue.begin(), newValue.end());
    buffer.resize(std::max((size_t)1024, newValue.size() + 256));
    buffer[newValue.size()] = '\0';

    bool defChanged = false;
    if (defArr){
        defChanged = (newValue != *defArr);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    bool inputChanged = false;
    const bool suggestions = settings.stringSuggestions && type == RowPropertyType::String;
    if (type == RowPropertyType::MultilineString){
        inputChanged = ImGui::InputTextMultiline(("##input_string_"+id).c_str(), buffer.data(), buffer.size(), ImVec2(0, ImGui::GetTextLineHeight() * 6));
    }else{
        if (suggestions)
            ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x));
        if (settings.stringChoices){
            // a fixed set of values: the row's value is one of them (another shows as it is)
            std::string shown = dif ? std::string("-") : newValue;
            for (const auto& [choice, name] : *settings.stringChoices)
                if (!dif && choice == newValue) shown = name;
            if (ImGui::BeginCombo(("##input_string_"+id).c_str(), shown.c_str())){
                for (const auto& [choice, name] : *settings.stringChoices){
                    if (ImGui::Selectable(name.c_str(), !dif && choice == newValue) && (dif || choice != newValue)){
                        for (Entity& entity : entities){
                            cmd = new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, id, choice, settings.onValueChanged);
                            submitRowCommand(sceneProject, cpType, id);
                        }
                        finishProperty = true;
                    }
                }
                ImGui::EndCombo();
            }
        }else{
            inputChanged = ImGui::InputText(("##input_string_"+id).c_str(), buffer.data(), buffer.size());
        }
    }

    if (inputChanged){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, id, std::string(buffer.data()), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }
    if (dif)
        ImGui::PopStyleColor();

    if (suggestions){
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        const std::string popupId = "string_suggestions_" + id;
        if (ImGui::ArrowButton(("##suggest_" + id).c_str(), ImGuiDir_Down))
            ImGui::OpenPopup(popupId.c_str());
        if (ImGui::BeginPopup(popupId.c_str())){
            if (settings.stringSuggestions->empty() && settings.suggestionsEmpty)
                ImGui::TextDisabled("%s", settings.suggestionsEmpty);
            for (const std::string& option : *settings.stringSuggestions){
                if (ImGui::Selectable(option.c_str(), !dif && option == newValue)){
                    for (Entity& entity : entities){
                        cmd = new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, id, option, settings.onValueChanged);
                        CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                    }
                    finishProperty = true;
                }
            }
            ImGui::EndPopup();
        }
    }
}

void editor::InspectorWindow::propertyRowStringSet(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    std::vector<std::string> first;
    bool dif = false, any = false;
    const std::vector<std::string>* defaults = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defaults = static_cast<const std::vector<std::string>*>(prop.def);
        const std::vector<std::string>& current = *static_cast<std::vector<std::string>*>(prop.ref);
        if (any && current != first) dif = true;
        if (!any) first = current;
        any = true;
    }
    const bool defChanged = defaults && first != *defaults;
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<std::vector<std::string>>(project, sceneProject->id, entity, cpType, id, *defaults, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }
    std::string shown;
    for (const std::string& value : first) shown += (shown.empty() ? "" : ", ") + value;
    if (dif) shown = "-";
    else if (shown.empty()) shown = "None";
    if (ImGui::BeginCombo(("##input_set_"+id).c_str(), shown.c_str())){
        for (const auto& [choice, name] : *settings.stringChoices){
            bool on = std::find(first.begin(), first.end(), choice) != first.end();
            if (ImGui::Selectable(name.c_str(), on, ImGuiSelectableFlags_DontClosePopups)){
                std::vector<std::string> next = first;
                if (on) next.erase(std::remove(next.begin(), next.end(), choice), next.end());
                else next.push_back(choice);
                for (Entity& entity : entities){
                    cmd = new PropertyCmd<std::vector<std::string>>(project, sceneProject->id, entity, cpType, id, next, settings.onValueChanged);
                    submitRowCommand(sceneProject, cpType, id);
                }
                finishProperty = true;
            }
        }
        ImGui::EndCombo();
    }
}

void editor::InspectorWindow::propertyRowBool(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    bool* value = nullptr;
    std::map<Entity, bool> eValue;
    bool dif = false;
    bool* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<bool*>(prop.def);
        eValue[entity] = *static_cast<bool*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    bool newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = (newValue != *defArr);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<bool>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_CheckMark, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    if (ImGui::Checkbox(("##checkbox_"+id).c_str(), &newValue)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<bool>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }
    if (dif)
        ImGui::PopStyleColor();

    if (!settings.help.empty()){
        ImGui::SameLine(); helpMarker(settings.help);
    }
}

void editor::InspectorWindow::propertyRowFloat(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    float* value = nullptr;
    std::map<Entity, float> eValue;
    bool dif = false;
    float* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<float*>(prop.def);
        eValue[entity] = *static_cast<float*>(prop.ref);
        if (type == RowPropertyType::HalfCone){
            eValue[entity] = Angle::radToDefault(std::acos(eValue[entity]) * 2);
        }
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    float newValue = *value;

    bool defChanged = false;
    if (defArr){
        if (type == RowPropertyType::HalfCone){
            float def = *defArr;
            defChanged = (newValue != Angle::radToDefault(std::acos(def) * 2));
        }else{
            defChanged = (newValue != *defArr);
        }
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<float>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    float v_min = (0.0F);
    float v_max = (0.0F);
    if (type == RowPropertyType::Float_0_1){
        v_min = 0.0F;
        v_max = 1.0F;
    }else if (type == RowPropertyType::FloatPositive){
        v_min = 0.0F;
        v_max = FLT_MAX;
    }

    std::string newFormat = settings.format;
    if (type == RowPropertyType::HalfCone){
        newFormat = std::string(settings.format) + "°";
    }

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    const NumericUnit floatUnit = type == RowPropertyType::HalfCone ? NumericUnit::Degrees : settings.unit;
    // a property with a range is a slider (logarithmic when it says so)
    const bool slider = type != RowPropertyType::HalfCone && settings.floatMin < settings.floatMax;
    const bool editedFloat = numericField(floatUnit, entities.size(), false, [&]() {
        if (slider){
            ImGuiSliderFlags flags = ImGuiSliderFlags_AlwaysClamp | (settings.logarithmic ? ImGuiSliderFlags_Logarithmic : 0);
            return ImGui::SliderFloat(("##input_float_"+id).c_str(), &newValue, settings.floatMin, settings.floatMax, newFormat.c_str(), flags);
        }
        return ImGui::DragFloat(("##input_float_"+id).c_str(), &newValue, settings.stepSize, v_min, v_max, newFormat.c_str());
    });
    const std::vector<double> perObjectFloat = perObjectValues(editedFloat, entities, [&](Entity e) { return eValue[e]; }, floatUnit);
    if (editedFloat){
        size_t objectIndexFloat = 0;
        for (Entity& entity : entities){
            if (!perObjectFloat.empty()) newValue = static_cast<float>(perObjectFloat[objectIndexFloat++]);
            if (type == RowPropertyType::HalfCone){
                cmd = new PropertyCmd<float>(project, sceneProject->id, entity, cpType, id, cos(Angle::defaultToRad(newValue / 2)), settings.onValueChanged);
            }else{
                cmd = new PropertyCmd<float>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            }
            submitRowCommand(sceneProject, cpType, id);
        }
    }
    if (dif)
        ImGui::PopStyleColor();

    if (!settings.help.empty()){
        ImGui::SameLine(); helpMarker(settings.help);
    }
}

void editor::InspectorWindow::propertyRowDouble(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    double* value = nullptr;
    std::map<Entity, double> eValue;
    bool dif = false;
    double* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<double*>(prop.def);
        eValue[entity] = *static_cast<double*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    double newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = (newValue != *defArr);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<double>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    double v_min = 0.0;
    double v_max = DBL_MAX;
    const void* minPtr = nullptr;
    const void* maxPtr = nullptr;
    if (type == RowPropertyType::DoublePositive){
        minPtr = &v_min;
        maxPtr = &v_max;
    }

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    if (ImGui::DragScalar(("##input_double_"+id).c_str(), ImGuiDataType_Double, &newValue, settings.stepSize, minPtr, maxPtr, settings.format)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<double>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }
    if (dif)
        ImGui::PopStyleColor();

    if (!settings.help.empty()){
        ImGui::SameLine(); helpMarker(settings.help);
    }
}

void editor::InspectorWindow::propertyRowLayerMask(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    std::map<Entity, unsigned int> eValue;
    bool dif = false;
    unsigned int* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<unsigned int*>(prop.def);
        eValue[entity] = *static_cast<unsigned int*>(prop.ref);
        if (eValue[entity] != eValue[entities[0]])
            dif = true;
    }
    const unsigned int value = eValue[entities[0]];

    bool defChanged = defArr && (dif || value != *defArr);
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
        finishProperty = true;
    }

    // the bits of the layers that have a name, the only ones Unity lists
    uint32_t namedMask = 0;
    for (int layer = 0; layer < MAX_LAYERS; layer++){
        if (!TagManager::layerToName(layer).empty()) namedMask |= (1u << layer);
    }

    auto setMask = [&](auto computeValue){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, computeValue(eValue[entity]), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
        finishProperty = true;
    };

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    const bool comboOpen = ImGui::BeginCombo(("##layermask_" + id).c_str(), dif ? "-" : layerMaskLabel(value).c_str());
    if (dif)
        ImGui::PopStyleColor();
    if (comboOpen){
        // Unity's mask field: toggles keep the list open, Nothing and Everything set every bit
        ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
        if (ImGui::MenuItem("Nothing", nullptr, !dif && value == LAYER_MASK_NOTHING)){
            setMask([](unsigned int){ return (unsigned int)LAYER_MASK_NOTHING; });
        }
        if (ImGui::MenuItem("Everything", nullptr, !dif && value == LAYER_MASK_EVERYTHING)){
            setMask([](unsigned int){ return (unsigned int)LAYER_MASK_EVERYTHING; });
        }
        for (int layer = 0; layer < MAX_LAYERS; layer++){
            const std::string name = TagManager::layerToName(layer);
            if (name.empty()) continue;
            const uint32_t bit = 1u << layer;
            bool allOn = true;
            for (Entity& entity : entities){
                if (!(eValue[entity] & bit)) allOn = false;
            }
            if (ImGui::MenuItem((std::to_string(layer) + ": " + name).c_str(), nullptr, allOn)){
                if (allOn){
                    setMask([bit](unsigned int old){ return old & ~bit; });
                }else{
                    // every named layer on reads as Everything, as Unity stores it
                    setMask([bit, namedMask](unsigned int old){
                        unsigned int updated = old | bit;
                        return ((updated & namedMask) == namedMask) ? (unsigned int)LAYER_MASK_EVERYTHING : updated;
                    });
                }
            }
        }
        ImGui::PopItemFlag();
        ImGui::EndCombo();
    }

    if (!settings.help.empty()){
        ImGui::SameLine(); helpMarker(settings.help);
    }
}

void editor::InspectorWindow::propertyRowUInt(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    unsigned int* value = nullptr;
    std::map<Entity, unsigned int> eValue;
    bool dif = false;
    unsigned int* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<unsigned int*>(prop.def);
        eValue[entity] = *static_cast<unsigned int*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    unsigned int newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = (newValue != *defArr);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    if (ImGui::DragInt(("##input_uint_"+id).c_str(), (int*)&newValue, static_cast<int>(ceil(settings.stepSize)), 0.0f, INT_MAX)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }
    if (dif)
        ImGui::PopStyleColor();
}

void editor::InspectorWindow::propertyRowInt(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    int* value = nullptr;
    std::map<Entity, int> eValue;
    bool dif = false;
    int* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<int*>(prop.def);
        eValue[entity] = *static_cast<int*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    int newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = (newValue != *defArr);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<int>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    // Clamp (drag and typed) only when a real range is configured; otherwise stay
    // unbounded as before (ImGui treats min == max as "no limit").
    const bool clampInt = settings.intMax > settings.intMin;
    const bool editedInt = numericField(settings.unit, entities.size(), true, [&]() {
        return ImGui::DragInt(("##input_int_"+id).c_str(), &newValue, static_cast<int>(ceil(settings.stepSize)),
                              clampInt ? settings.intMin : 0, clampInt ? settings.intMax : 0, "%d",
                              clampInt ? ImGuiSliderFlags_AlwaysClamp : 0);
    });
    const std::vector<double> perObjectInt = perObjectValues(editedInt, entities, [&](Entity e) { return eValue[e]; }, settings.unit, true);
    if (editedInt){
        size_t objectIndexInt = 0;
        for (Entity& entity : entities){
            if (!perObjectInt.empty()) {
                newValue = static_cast<int>(perObjectInt[objectIndexInt++]);
                if (clampInt) newValue = std::clamp(newValue, settings.intMin, settings.intMax);
            }
            cmd = new PropertyCmd<int>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }
    if (dif)
        ImGui::PopStyleColor();
}

void editor::InspectorWindow::propertyRowColor3L(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold){
    Vector3* value = nullptr;
    std::map<Entity, Vector3> eValue;
    bool dif = false;
    float* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<float*>(prop.def);
        eValue[entity] = *static_cast<Vector3*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    Vector3 newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = compareVectorFloat((float*)value, defArr, 3, compThreshold);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Vector3>(project, sceneProject->id, entity, cpType, id, static_cast<Vector3>(defArr), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    // the Color window (S27 R1-R3): one session is one undo step for every selected GameObject
    ui::ColorFieldOptions colorOptions;
    colorOptions.alpha = false;
    colorOptions.hdr = settings.colorHdr;
    colorOptions.linearStorage = !settings.colorSrgb;
    colorOptions.label = label.c_str();
    colorOptions.mixed = dif;
    const ui::EditPhase colorPhase = ui::colorField((label+"##color_"+id).c_str(), newValue, colorOptions);
    if (colorPhase == ui::EditPhase::Begin){
        ui::ColorPickerWindow::beginEdit(CommandHandle::get(project->getSelectedSceneId()), label.c_str());
    }else if (colorPhase == ui::EditPhase::Changing){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Vector3>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }
}

void editor::InspectorWindow::propertyRowCurve(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    // an animation curve (S27 R9): the Curve field, each window gesture one undo step
    Curve* value = nullptr;
    std::map<Entity, Curve> eValue;
    bool dif = false;
    const Curve* defValue = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defValue = static_cast<const Curve*>(prop.def);
        eValue[entity] = *static_cast<Curve*>(prop.ref);
        if (value && *value != eValue[entity])
            dif = true;
        value = &eValue[entity];
    }
    const bool defChanged = defValue && value && *value != *defValue;
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent) && defValue){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Curve>(project, sceneProject->id, entity, cpType, id, *defValue, settings.onValueChanged);
            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
            finishProperty = true;
        }
    }
    ui::CurveFieldOptions curveOptions;
    curveOptions.range = curveops::CurveRange{0.0f, settings.curveValueMin, 1.0f, settings.curveValueMax, false};
    curveOptions.label = label.c_str();
    curveOptions.mixed = dif;
    curveOptions.resetValue = defValue;
    Curve newValue = value ? *value : Curve();
    const ui::EditPhase curvePhase = ui::curveField(("##curve_" + id).c_str(), newValue, curveOptions);
    if (curvePhase == ui::EditPhase::Begin){
        ui::beginFieldEdit(CommandHandle::get(project->getSelectedSceneId()), label.c_str());
    }else if (curvePhase == ui::EditPhase::Changing || curvePhase == ui::EditPhase::Applied){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Curve>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
        }
        if (curvePhase == ui::EditPhase::Applied) finishProperty = true;
    }
}

void editor::InspectorWindow::propertyRowColor4L(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings, float compThreshold){
    Vector4* value = nullptr;
    std::map<Entity, Vector4> eValue;
    bool dif = false;
    float* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<float*>(prop.def);
        eValue[entity] = *static_cast<Vector4*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    Vector4 newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = compareVectorFloat((float*)value, defArr, 4, compThreshold);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Vector4>(project, sceneProject->id, entity, cpType, id, static_cast<Vector4>(defArr), settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    ui::ColorFieldOptions colorOptions;
    colorOptions.alpha = true;
    colorOptions.hdr = settings.colorHdr;
    colorOptions.linearStorage = !settings.colorSrgb;
    colorOptions.label = label.c_str();
    colorOptions.mixed = dif;
    const ui::EditPhase colorPhase = ui::colorField((label+"##color_"+id).c_str(), newValue, colorOptions);
    UIProbe::item("inspector.color." + id);
    if (colorPhase == ui::EditPhase::Begin){
        ui::ColorPickerWindow::beginEdit(CommandHandle::get(project->getSelectedSceneId()), label.c_str());
    }else if (colorPhase == ui::EditPhase::Changing){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Vector4>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
    }
}

void editor::InspectorWindow::propertyRowIntSlider(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    int* value = nullptr;
    std::map<Entity, int> eValue;
    bool dif = false;
    void* defArr = nullptr;
    std::vector<int>* sliderValues = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = prop.def;
        sliderValues = settings.sliderValues;
        if (type == RowPropertyType::IntSlider) {
            eValue[entity] = *static_cast<int*>(prop.ref);
        } else {
            eValue[entity] = *static_cast<unsigned int*>(prop.ref);
        }
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    int newValue = *value;

    bool defChanged = false;
    if (defArr){
        if (type == RowPropertyType::IntSlider) {
            defChanged = (newValue != *static_cast<int*>(defArr));
        } else {
            defChanged = (newValue != *static_cast<unsigned int*>(defArr));
        }
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            if (type == RowPropertyType::IntSlider) {
                cmd = new PropertyCmd<int>(project, sceneProject->id, entity, cpType, id, *static_cast<int*>(defArr), settings.onValueChanged);
            } else {
                cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, *static_cast<unsigned int*>(defArr), settings.onValueChanged);
            }
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    // Find current value index in the slider values array
    int currentIndex = 0;
    for (size_t i = 0; i < sliderValues->size(); ++i) {
        if ((*sliderValues)[i] == newValue) {
            currentIndex = static_cast<int>(i);
            break;
        }
    }

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    // Create format string with current value
    char formatStr[32];
    snprintf(formatStr, sizeof(formatStr), "%d", (*sliderValues)[currentIndex]);

    if (ImGui::SliderInt(("##intslider_"+id).c_str(), &currentIndex, 0, static_cast<int>(sliderValues->size() - 1), formatStr)) {
        int newSliderValue = (*sliderValues)[currentIndex];
        for (Entity& entity : entities){
            if (type == RowPropertyType::IntSlider) {
                cmd = new PropertyCmd<int>(project, sceneProject->id, entity, cpType, id, newSliderValue, settings.onValueChanged);
            } else {
                cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, static_cast<unsigned int>(newSliderValue), settings.onValueChanged);
            }
            submitRowCommand(sceneProject, cpType, id);
        }
    }

    if (dif)
        ImGui::PopStyleColor();
}

void editor::InspectorWindow::propertyRowEnum(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    int* value = nullptr;
    std::map<Entity, int> eValue;
    bool dif = false;
    // (read at the property's own width: an enum may be one byte)
    bool hasDefault = false;
    int defStored = 0;
    std::vector<EnumEntry>* enumEntries = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        hasDefault = prop.def != nullptr;
        if (hasDefault) defStored = (int)readPropertyInteger(prop, prop.def);
        enumEntries = settings.enumEntries;
        eValue[entity] = (int)readPropertyInteger(prop, prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    int item_current = 0;
    // Find current index in enumEntries
    for (size_t i = 0; i < enumEntries->size(); ++i) {
        if ((*enumEntries)[i].value == *value) {
            item_current = static_cast<int>(i);
            break;
        }
    }
    int item_default = item_current;

    bool defChanged = false;
    if (hasDefault){
        int defValue = defStored;
        // Find index of default value in enumEntries
        for (size_t i = 0; i < enumEntries->size(); ++i) {
            if ((*enumEntries)[i].value == defValue) {
                item_default = static_cast<int>(i);
                break;
            }
        }
        defChanged = (item_current != item_default);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            int defValue = (*enumEntries)[item_default].value;
            cmd = new PropertyCmd<int>(project, sceneProject->id, entity, cpType, id, defValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    // Build names array
    std::vector<const char*> names;
    for (const auto& entry : *enumEntries) {
        names.push_back(entry.name);
    }

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    bool chosen = false;
    if (settings.enumExtraLabel) {
        // a value not among the entries (a removed Sorting Layer) shows as its number
        const bool known = !enumEntries->empty() && (*enumEntries)[(size_t)item_current].value == *value;
        const std::string preview = known ? std::string(names[(size_t)item_current]) : std::to_string(*value);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo(("##combo_" + id).c_str(), preview.c_str())) {
            for (size_t i = 0; i < names.size(); i++) {
                const bool selected = known && (int)i == item_current;
                if (ImGui::Selectable(names[i], selected) && !selected) {
                    item_current = (int)i;
                    chosen = true;
                }
            }
            ImGui::Separator();
            if (ImGui::Selectable(settings.enumExtraLabel) && settings.enumExtraAction)
                settings.enumExtraAction();
            ImGui::EndCombo();
        }
    } else {
        // a value wider than its box ends with an ellipsis, whole in the tooltip and the list
        chosen = textfit::combo(("##combo_" + id).c_str(), &item_current, names.data(), static_cast<int>(names.size()));
    }
    if (chosen) {
        int newValue = (*enumEntries)[item_current].value;
        for (Entity& entity : entities){
            cmd = new PropertyCmd<int>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
        finishProperty = true;
    }
    if (dif)
        ImGui::PopStyleColor();
}

void editor::InspectorWindow::propertyRowEase(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    Ease* value = nullptr;
    std::map<Entity, Ease> eValue;
    bool dif = false;
    Ease* defValue = nullptr;
    std::vector<EnumEntry>* enumEntries = settings.enumEntries ? settings.enumEntries : &editor::inspectorwindow::entriesEaseType;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defValue = static_cast<Ease*>(prop.def);
        eValue[entity] = *static_cast<Ease*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    int item_current = 0;
    EaseType currentType = value ? value->getType() : EaseType::LINEAR;
    for (size_t i = 0; i < enumEntries->size(); ++i) {
        if ((*enumEntries)[i].value == static_cast<int>(currentType)) {
            item_current = static_cast<int>(i);
            break;
        }
    }

    int item_default = item_current;
    bool defChanged = false;
    if (defValue){
        EaseType defaultType = defValue->getType();
        for (size_t i = 0; i < enumEntries->size(); ++i) {
            if ((*enumEntries)[i].value == static_cast<int>(defaultType)) {
                item_default = static_cast<int>(i);
                break;
            }
        }
        defChanged = (currentType != defaultType);
    }

    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            Ease defaultEase(static_cast<EaseType>((*enumEntries)[item_default].value));
            cmd = new PropertyCmd<Ease>(project, sceneProject->id, entity, cpType, id, defaultEase, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    std::vector<const char*> names;
    for (const auto& entry : *enumEntries) {
        names.push_back(entry.name);
    }

    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    if (textfit::combo(("##combo_" + id).c_str(), &item_current, names.data(), static_cast<int>(names.size()))) {
        EaseType newType = static_cast<EaseType>((*enumEntries)[item_current].value);
        for (Entity& entity : entities){
            Ease newValue = eValue[entity];
            newValue.setType(newType);
            cmd = new PropertyCmd<Ease>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
        finishProperty = true;
    }
    if (dif)
        ImGui::PopStyleColor();
}

void editor::InspectorWindow::propertyRowGradient(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    // a colour gradient (S27 R12): the Gradient field, each Gradient Editor gesture one undo step
    Gradient* value = nullptr;
    std::map<Entity, Gradient> eValue;
    bool dif = false;
    const Gradient* defValue = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defValue = static_cast<const Gradient*>(prop.def);
        eValue[entity] = *static_cast<Gradient*>(prop.ref);
        if (value && *value != eValue[entity])
            dif = true;
        value = &eValue[entity];
    }
    const bool defChanged = defValue && value && *value != *defValue;
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent) && defValue){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Gradient>(project, sceneProject->id, entity, cpType, id, *defValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }
    ui::GradientFieldOptions gradientOptions;
    gradientOptions.label = label.c_str();
    gradientOptions.mixed = dif;
    Gradient newValue = value ? *value : Gradient();
    const ui::EditPhase gradientPhase = ui::gradientField(("##gradient_" + id).c_str(), newValue, gradientOptions);
    if (gradientPhase == ui::EditPhase::Begin){
        ui::beginFieldEdit(CommandHandle::get(project->getSelectedSceneId()), label.c_str());
    }else if (gradientPhase == ui::EditPhase::Changing || gradientPhase == ui::EditPhase::Applied){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Gradient>(project, sceneProject->id, entity, cpType, id, newValue, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
        if (gradientPhase == ui::EditPhase::Applied) finishProperty = true;
    }
    if (!settings.help.empty()){
        ImGui::SameLine();
        helpMarker(settings.help);
    }
}

void editor::InspectorWindow::propertyRowFont(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    FontArray* value = nullptr;
    std::map<Entity, FontArray> eValue;
    bool dif = false;
    FontArray* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<FontArray*>(prop.def);
        eValue[entity] = *static_cast<FontArray*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    FontArray newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = (newValue != *defArr);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<FontArray>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    // the row edits the main font, the fallbacks are in the popup
    bool hasFallbacks = false;
    for (size_t slot = 1; slot < newValue.size(); slot++){
        if (!newValue[slot].empty()){
            hasFallbacks = true;
            break;
        }
    }

    // OpenPopup only reaches BeginPopup from the same id scope, outside drawFontSlot
    bool openFallbacks = false;

    drawFontSlot(cpType, id, 0, dif, newValue, sceneProject, entities, settings.onValueChanged, -1.0f,
        [&openFallbacks, hasFallbacks](const ImVec2& buttonSize){
            if (hasFallbacks)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
            if (ImGui::Button(ICON_FA_LAYER_GROUP, buttonSize)) {
                openFallbacks = true;
            }
            if (hasFallbacks)
                ImGui::PopStyleColor();
            ImGui::SetItemTooltip("Additional fonts, used for what the main font misses");
        });

    const std::string fallbacksPopup = "fontfallbackspopup_" + id;
    if (openFallbacks){
        ImGui::OpenPopup(fallbacksPopup.c_str());
    }
    drawFontFallbacksPopup(fallbacksPopup.c_str(), cpType, id, sceneProject, entities, settings.onValueChanged);
}

void editor::InspectorWindow::propertyRowTexture(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    Texture* value = nullptr;
    std::map<Entity, Texture> eValue;
    bool dif = false;
    Texture* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<Texture*>(prop.def);
        eValue[entity] = *static_cast<Texture*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    Texture newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = (newValue != *defArr);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    ImGui::BeginGroup();
    ImGui::PushID(("texture_"+id).c_str());

    ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Colors::filenameLabel);

    bool isCameraTexture = CameraTextureLink::isCameraTexture(newValue);
    bool isFluidTexture = FluidTextureLink::isFluidTexture(newValue);
    const bool isVideoTexture = VideoTextureLink::isVideoTexture(newValue);

    float thumbSize = ImGui::GetFrameHeight() * 3;
    Texture* thumbTexture = findThumbnail(newValue.getPath());
    if (thumbTexture) {
        ImU32 border_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
        if (dif){
            border_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        }
        drawImageWithBorderAndRounding(thumbTexture, ImVec2(thumbSize, thumbSize), ImGui::GetStyle().FrameRounding, border_col);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            Widgets::image(Backend::getImGuiTexture(thumbTexture->getRender()), ImVec2(thumbTexture->getWidth(), thumbTexture->getHeight()));
            ImGui::EndTooltip();
        }
    } else if ((isCameraTexture || isFluidTexture || isVideoTexture) && newValue.isFramebuffer() && newValue.getFramebuffer()->isCreated()) {
        // live preview of the linked camera framebuffer or fluid output
        ImU32 border_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
        if (dif){
            border_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        }
        drawImageWithBorderAndRounding(&newValue, ImVec2(thumbSize, thumbSize), ImGui::GetStyle().FrameRounding, border_col);
    }

    // sampler settings (min/mag filter, wrap) only apply to an actual image texture,
    // not to a camera/framebuffer link or an empty slot
    bool showTexSettings = settings.allowTextureSettings && !isCameraTexture && !isFluidTexture && !isVideoTexture && !newValue.empty();

    ImVec2 texButtonSize = ImGui::CalcItemSize(ImVec2(0, 0), ImGui::GetFrameHeight(), ImGui::GetFrameHeight());
    // reserve room for the action buttons (file + camera + fluid, plus a settings button
    // when applicable), with one gap between each item and a trailing gap on the right
    int texButtonCount = settings.allowCameraTexture ? 3 : 1;
    if (showTexSettings) texButtonCount++;
    if (settings.extraButton) texButtonCount++;
    float texButtonsReserve = texButtonSize.x * texButtonCount + ImGui::GetStyle().ItemSpacing.x * (texButtonCount + 1);
    ImGui::BeginChild("textureframe", ImVec2(-texButtonsReserve, ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2),
        false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    // the file's name, never the pool id ("ship.png", not "sprites/ship.png|alphaborder")
    const TextureSlotLabel slotLabel = textureSlotLabel(newValue, [this](const std::string& path) {
        return project->assetHintToProjectPath(path, AssetPathBase::Assets);
    });
    std::string texName = slotLabel.text;
    if (isCameraTexture) {
        texName = std::string(ICON_FA_VIDEO) + " " + CameraTextureLink::cameraName(sceneProject->scene, newValue);
    } else if (isFluidTexture) {
        texName = std::string(ICON_FA_DROPLET) + " " + FluidTextureLink::fluidName(sceneProject->scene, newValue);
    } else if (isVideoTexture) {
        texName = std::string(ICON_FA_FILM) + " " + VideoTextureLink::videoName(sceneProject->scene, newValue);
    }
    // S04 R28: a reference whose asset is gone stays, shown red with its last path
    std::string missingTooltip;
    if (!isCameraTexture && !newValue.getPath(0).empty() && project->getAssetDatabase().isOpen()) {
        const std::string hint = project->assetHintToProjectPath(newValue.getPath(0), AssetPathBase::Assets);
        if (!project->getAssetDatabase().resolve(newValue.getPathGuid(0), hint, AssetType::Texture, true).found()) {
            texName = "Missing (" + std::filesystem::path(newValue.getPath(0)).filename().string() + ")";
            missingTooltip = "Missing (GUID " + (newValue.getPathGuid(0).isNull() ? std::string("none") : newValue.getPathGuid(0).str()) +
                             ")\nLast path: " + newValue.getPath(0);
        }
    }

    float textWidth = ImGui::CalcTextSize(texName.c_str()).x;
    float availWidth = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(availWidth - textWidth - 2);
    ImGui::SetCursorPosY(ImGui::GetStyle().FramePadding.y);
    if (!missingTooltip.empty())
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.35f, 0.35f, 1.0f));
    else if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::Text("%s", texName.c_str());
    if (!missingTooltip.empty() || dif)
        ImGui::PopStyleColor();

    ImGui::EndChild();
    if (!missingTooltip.empty()){
        ImGui::SetItemTooltip("%s", missingTooltip.c_str());
    } else if (!slotLabel.tooltip.empty()){
        ImGui::SetItemTooltip("%s", (isCameraTexture || isFluidTexture || isVideoTexture ? newValue.getId() : slotLabel.tooltip).c_str());
    }
    ImGui::PopStyleColor();

    ImGui::SameLine();

    // no horizontal frame padding so the icons fit centered in the square buttons
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, ImGui::GetStyle().FramePadding.y));

    if (ImGui::Button(ICON_FA_FOLDER_OPEN, texButtonSize)) {
        std::string path = editor::FileDialogs::openFileDialog(project->getAssetsPath().string(), FILE_DIALOG_IMAGE);
        if (!path.empty()) {
            std::filesystem::path assetsPath = project->getAssetsPath();
            std::filesystem::path filePath = std::filesystem::absolute(path);

            // References are stored relative to the assets root
            std::error_code ec;
            auto relative = std::filesystem::relative(filePath, assetsPath, ec);
            if (ec || relative.empty() || *relative.begin() == "..") {
                ImGui::OpenPopup("File Import Error");
            }else{
                Texture texture(FileUtils::pathToGenericUtf8(relative));
                for (Entity& entity : entities){
                    cmd = editor::inspectorwindow::textureAssignmentCmd(project, sceneProject, entity, cpType, id, texture, settings.onValueChanged);
                    submitRowCommand(sceneProject, cpType, id);
                    finishProperty = true;
                }
            }
        }
    }
    ImGui::SetItemTooltip("Image file");

    if (settings.allowCameraTexture) {
        ImGui::SameLine();

        if (ImGui::Button(ICON_FA_VIDEO, texButtonSize)) {
            ImGui::OpenPopup("cameratexturepopup");
        }
        ImGui::SetItemTooltip("Camera as source (render to texture)");

        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_DROPLET, texButtonSize)) {
            ImGui::OpenPopup("fluidtexturepopup");
        }
        UIProbe::item("texture.fluid." + id);
        ImGui::SetItemTooltip("Fluid Simulation as source (its output, live)");
    }

    if (showTexSettings) {
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_SLIDERS, texButtonSize)) {
            ImGui::OpenPopup("texturesettingspopup");
        }
        ImGui::SetItemTooltip("Texture settings (filter, wrap, SVG scale)");
    }

    if (settings.extraButton) {
        ImGui::SameLine();
        settings.extraButton(texButtonSize);
    }

    ImGui::PopStyleVar();

    drawTextureSettingsPopup("texturesettingspopup", cpType, id, sceneProject, entities, settings.onValueChanged);

    if (settings.allowCameraTexture && ImGui::BeginPopup("cameratexturepopup")) {
        Scene* scene = sceneProject->scene;
        auto camerasArray = scene->getComponentArray<CameraComponent>();
        bool hasCamera = false;
        for (size_t c = 0; c < camerasArray->size(); c++) {
            Entity cameraEntity = camerasArray->getEntity(c);
            // only user scene entities; skips editor-internal cameras
            if (std::find(sceneProject->entities.begin(), sceneProject->entities.end(), cameraEntity) == sceneProject->entities.end())
                continue;

            hasCamera = true;
            std::string cameraLabel = std::string(ICON_FA_VIDEO) + " " + entityDisplayName(scene->getEntityName(cameraEntity), cameraEntity);
            if (ImGui::MenuItem(cameraLabel.c_str())) {
                applyCameraTexture(cameraEntity, cpType, id, sceneProject, entities, settings.onValueChanged);
                finishProperty = true;
            }
        }
        if (!hasCamera) {
            ImGui::TextDisabled("No camera in scene");
        }
        // the Video Players' render textures (video|<entity>)
        if (scene->isComponentRegistered<VideoPlayerComponent>()) {
            auto videosArray = scene->getComponentArray<VideoPlayerComponent>();
            bool separated = false;
            for (size_t v = 0; v < videosArray->size(); v++) {
                Entity videoEntity = videosArray->getEntity(v);
                if (std::find(sceneProject->entities.begin(), sceneProject->entities.end(), videoEntity) == sceneProject->entities.end())
                    continue;
                if (!separated) {
                    ImGui::Separator();
                    separated = true;
                }
                const std::string videoLabel = std::string(ICON_FA_FILM) + " Video Player: " + entityDisplayName(scene->getEntityName(videoEntity), videoEntity) +
                                               "##video_" + std::to_string(videoEntity);
                const bool linked = VideoTextureLink::parse(newValue.getId()) == videoEntity && !dif;
                if (ImGui::MenuItem(videoLabel.c_str(), nullptr, linked)) {
                    applyVideoTexture(videoEntity, cpType, id, sceneProject, entities, settings.onValueChanged);
                    finishProperty = true;
                }
                UIProbe::item("texture.video.item." + std::to_string(videoEntity));
            }
        }
        ImGui::EndPopup();
    }

    if (settings.allowCameraTexture && ImGui::BeginPopup("fluidtexturepopup")) {
        Scene* scene = sceneProject->scene;
        auto fluidsArray = scene->getComponentArray<FluidSimulationComponent>();
        bool hasFluid = false;
        for (size_t f = 0; f < fluidsArray->size(); f++) {
            Entity fluidEntity = fluidsArray->getEntity(f);
            // only user scene entities
            if (std::find(sceneProject->entities.begin(), sceneProject->entities.end(), fluidEntity) == sceneProject->entities.end())
                continue;

            hasFluid = true;
            const FluidSimulationComponent& fluid = fluidsArray->getComponentFromIndex(f);
            std::string fluidLabel = std::string(ICON_FA_DROPLET) + " " + entityDisplayName(scene->getEntityName(fluidEntity), fluidEntity) + "##fluid_" + std::to_string(fluidEntity);
            const bool linked = FluidTextureLink::parse(newValue.getId()) == fluidEntity && !dif;
            if (ImGui::MenuItem(fluidLabel.c_str(), nullptr, linked)) {
                applyFluidTexture(fluidEntity, cpType, id, sceneProject, entities, settings.onValueChanged);
                finishProperty = true;
            }
            UIProbe::item("texture.fluid.item." + std::to_string(fluidEntity));
            if (fluid.output != FluidOutput::TEXTURE) {
                ImGui::SetItemTooltip("Its output; it is also drawn %s. Output Texture draws it only here.",
                                      fluid.output == FluidOutput::SCREEN ? "over the screen" : "on its own GameObject");
            }
        }
        if (!hasFluid) {
            ImGui::TextDisabled("No Fluid Simulation in scene");
            ImGui::SetItemTooltip("GameObject > Effects > Fluid Simulation");
        }
        ImGui::EndPopup();
    }

    // Error popup modal
    if (EditorModal::begin("File Import Error", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Selected file must be within the assets directory.");
        EditorModal::message("Selected file must be within the assets directory.");
        ImGui::Separator();

        float buttonWidth = 120;
        float windowWidth = ImGui::GetWindowSize().x;
        ImGui::SetCursorPosX((windowWidth - buttonWidth) * 0.5f);
        if (EditorModal::button("OK", "ok", ImVec2(120, 0))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::PopID();
    ImGui::EndGroup();

    dragDropResourcesTexture(cpType, id, sceneProject, entities);
}

void editor::InspectorWindow::propertyRowTextureCube(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    Texture* value = nullptr;
    std::map<Entity, Texture> eValue;
    bool dif = false;
    Texture* defArr = nullptr;
    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defArr = static_cast<Texture*>(prop.def);
        eValue[entity] = *static_cast<Texture*>(prop.ref);
        if (value){
            if (*value != eValue[entity])
                dif = true;
        }
        value = &eValue[entity];
    }

    Texture newValue = *value;

    bool defChanged = false;
    if (defArr){
        defChanged = (newValue != *defArr);
    }
    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    ImGui::BeginGroup();
    ImGui::PushID(("texturecube_"+id).c_str());

    auto isSingleFileCube = [](const Texture& t) -> bool {
        for (size_t i = 1; i < 6; i++){
            if (!t.getPath(i).empty())
                return false;
        }
        return true;
    };

    if (!textureCubeSingleMode.count(id)){
        textureCubeSingleMode[id] = isSingleFileCube(newValue);
    }

    bool& singleMode = textureCubeSingleMode[id];

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Mode");
    ImGui::SameLine();
    {
        static const char* modeItems[] = {"Cubemap file", "Separate files"};
        int modeIndex = singleMode ? 0 : 1;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::Combo("##cube_mode", &modeIndex, modeItems, IM_ARRAYSIZE(modeItems))){
            singleMode = (modeIndex == 0);

            for (Entity& entity : entities){
                cmd = new PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
                submitRowCommand(sceneProject, cpType, id);
                finishProperty = true;
            }
        }
    }

    if (singleMode){
        std::string cubePath = newValue.getPath(0);
        std::string cubeName = cubePath;
        if (std::filesystem::exists(cubeName)) {
            cubeName = std::filesystem::path(cubeName).filename().string();
        }
        if (cubeName.empty()) {
            cubeName = "< Not set >";
        }

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Cubemap");
        ImGui::PopStyleVar();

        ImVec2 dragMin = ImGui::GetCursorScreenPos();
        ImVec2 dragMax = dragMin;

        float thumbSize = ImGui::GetFrameHeight() * 3;
        Texture* thumbTexture = findThumbnail(cubePath);
        if (thumbTexture) {
            ImU32 border_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
            if (dif){
                border_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            }
            drawImageWithBorderAndRounding(thumbTexture, ImVec2(thumbSize, thumbSize), ImGui::GetStyle().FrameRounding, border_col);
            if (ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                Widgets::image(Backend::getImGuiTexture(thumbTexture->getRender()), ImVec2(thumbTexture->getWidth(), thumbTexture->getHeight()));
                ImGui::EndTooltip();
            }
            dragMax = ImGui::GetItemRectMax();
        }

        float iconButtonWidth = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        float rowHeight = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2;

        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Colors::filenameLabel);

        ImGui::BeginChild("textureframe", ImVec2(- iconButtonWidth - ImGui::GetStyle().ItemSpacing.x, rowHeight),
            false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        float textWidth = ImGui::CalcTextSize(cubeName.c_str()).x;
        float availWidth = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(availWidth - textWidth - 2);
        ImGui::SetCursorPosY(ImGui::GetStyle().FramePadding.y);
        if (dif)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::Text("%s", cubeName.c_str());
        if (dif)
            ImGui::PopStyleColor();

        ImGui::EndChild();
        if (!cubePath.empty()){
            ImGui::SetItemTooltip("%s", cubePath.c_str());
        }

        ImGui::PopStyleColor();

        dragMax.x = std::max(dragMax.x, ImGui::GetItemRectMax().x);
        dragMax.y = std::max(dragMax.y, ImGui::GetItemRectMax().y);

        ImGui::SameLine();

        if (ImGui::Button(ICON_FA_FOLDER_OPEN)) {
            std::string path = editor::FileDialogs::openFileDialog(project->getAssetsPath().string(), FILE_DIALOG_IMAGE);
            if (!path.empty()) {
                std::filesystem::path assetsPath = project->getAssetsPath();
                std::filesystem::path filePath = std::filesystem::absolute(path);

                std::error_code ec;
                auto relative = std::filesystem::relative(filePath, assetsPath, ec);
                if (ec || relative.empty() || *relative.begin() == "..") {
                    ImGui::OpenPopup("File Import Error##cube");
                }else{
                    Texture texture = newValue;
                    texture.setCubeMap(FileUtils::pathToGenericUtf8(relative));
                    for (Entity& entity : entities){
                        cmd = new PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, texture, settings.onValueChanged);
                        submitRowCommand(sceneProject, cpType, id);
                        finishProperty = true;
                    }
                }
            }
        }

        dragMax.x = std::max(dragMax.x, ImGui::GetItemRectMax().x);
        dragMax.y = std::max(dragMax.y, ImGui::GetItemRectMax().y);

        dragDropResourcesTextureCube(cpType, id, dragMin, dragMax, sceneProject, entities);

        if (EditorModal::begin("File Import Error##cube", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Selected file must be within the assets directory.");
            EditorModal::message("Selected file must be within the assets directory.");
            ImGui::Separator();

            float buttonWidth = 120;
            float windowWidth = ImGui::GetWindowSize().x;
            ImGui::SetCursorPosX((windowWidth - buttonWidth) * 0.5f);
            if (EditorModal::button("OK", "ok", ImVec2(120, 0))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }else{
        // Engine cubemap indexing (sokol/OpenGL-style):
        // 0=(+X), 1=(-X), 2=(+Y), 3=(-Y), 4=(+Z), 5=(-Z)
        static const char* faceNames[6] = {"Positive X", "Negative X", "Positive Y", "Negative Y", "Positive Z", "Negative Z"};
        static const size_t faceIndexMap[6] = {0, 1, 2, 3, 4, 5};

        for (size_t uiFace = 0; uiFace < 6; uiFace++){
            const size_t faceIndex = faceIndexMap[uiFace];
            ImGui::PushID(static_cast<int>(uiFace));

            std::string facePath = newValue.getPath(faceIndex);
            std::string faceName = facePath;
            if (std::filesystem::exists(faceName)) {
                faceName = std::filesystem::path(faceName).filename().string();
            }
            if (faceName.empty()) {
                faceName = "< Not set >";
            }

            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", faceNames[uiFace]);
            ImGui::PopStyleVar();

            // Drag/drop target rect should cover thumbnail + path + button
            ImVec2 dragMin = ImGui::GetCursorScreenPos();
            ImVec2 dragMax = dragMin;

            float thumbSize = ImGui::GetFrameHeight() * 3;
            Texture* thumbTexture = findThumbnail(facePath);
            if (thumbTexture) {
                ImU32 border_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
                if (dif){
                    border_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                }
                drawImageWithBorderAndRounding(thumbTexture, ImVec2(thumbSize, thumbSize), ImGui::GetStyle().FrameRounding, border_col);
                if (ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    Widgets::image(Backend::getImGuiTexture(thumbTexture->getRender()), ImVec2(thumbTexture->getWidth(), thumbTexture->getHeight()));
                    ImGui::EndTooltip();
                }
                dragMax = ImGui::GetItemRectMax();
            }

            // Path row under thumbnail
            float iconButtonWidth = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            float rowHeight = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2;

            ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Colors::filenameLabel);

            ImGui::BeginChild("textureframe", ImVec2(- iconButtonWidth - ImGui::GetStyle().ItemSpacing.x, rowHeight),
                false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

            float textWidth = ImGui::CalcTextSize(faceName.c_str()).x;
            float availWidth = ImGui::GetContentRegionAvail().x;
            ImGui::SetCursorPosX(availWidth - textWidth - 2);
            ImGui::SetCursorPosY(ImGui::GetStyle().FramePadding.y);
            if (dif)
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            ImGui::Text("%s", faceName.c_str());
            if (dif)
                ImGui::PopStyleColor();

            ImGui::EndChild();
            if (!facePath.empty()){
                ImGui::SetItemTooltip("%s", facePath.c_str());
            }

            ImGui::PopStyleColor();

            dragMax.x = std::max(dragMax.x, ImGui::GetItemRectMax().x);
            dragMax.y = std::max(dragMax.y, ImGui::GetItemRectMax().y);

            ImGui::SameLine();

            if (ImGui::Button(ICON_FA_FOLDER_OPEN)) {
                std::string path = editor::FileDialogs::openFileDialog(project->getAssetsPath().string(), FILE_DIALOG_IMAGE);
                if (!path.empty()) {
                    std::filesystem::path assetsPath = project->getAssetsPath();
                    std::filesystem::path filePath = std::filesystem::absolute(path);

                    // References are stored relative to the assets root
                    std::error_code ec;
                    auto relative = std::filesystem::relative(filePath, assetsPath, ec);
                    if (ec || relative.empty() || *relative.begin() == "..") {
                        ImGui::OpenPopup("File Import Error##cube");
                    }else{
                        Texture texture = newValue;
                        texture.setCubePath(faceIndex, FileUtils::pathToGenericUtf8(relative));
                        for (Entity& entity : entities){
                            cmd = new PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, texture, settings.onValueChanged);
                            submitRowCommand(sceneProject, cpType, id);
                            finishProperty = true;
                        }
                    }
                }
            }

            dragMax.x = std::max(dragMax.x, ImGui::GetItemRectMax().x);
            dragMax.y = std::max(dragMax.y, ImGui::GetItemRectMax().y);

            dragDropResourcesTextureCube(cpType, id, dragMin, dragMax, sceneProject, entities, static_cast<int>(faceIndex));

            // Error popup modal
            if (EditorModal::begin("File Import Error##cube", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::Text("Selected file must be within the assets directory.");
                EditorModal::message("Selected file must be within the assets directory.");
                ImGui::Separator();

                float buttonWidth = 120;
                float windowWidth = ImGui::GetWindowSize().x;
                ImGui::SetCursorPosX((windowWidth - buttonWidth) * 0.5f);
                if (EditorModal::button("OK", "ok", ImVec2(120, 0))) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }

            ImGui::PopID();
        }
    }

    ImGui::PopID();
    ImGui::EndGroup();
}

void editor::InspectorWindow::propertyRowLocalEntity(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    Entity* value = nullptr;
    std::map<Entity, Entity> eValue;
    bool different = false;
    unsigned int* defVal = nullptr;

    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defVal = static_cast<unsigned int*>(prop.def);
        eValue[entity] = *static_cast<unsigned int*>(prop.ref);
        if (value && *value != eValue[entity]){
            different = true;
        }
        value = &eValue[entity];
    }

    Entity newValue = value ? *value : NULL_ENTITY;
    bool defChanged = (defVal && newValue != *defVal);

    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, *defVal, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    ImGui::BeginGroup();

    std::string entityName = "None";
    if (newValue != NULL_ENTITY && sceneProject->scene->isEntityCreated(newValue)) {
        entityName = sceneProject->scene->getEntityName(newValue);
        if (entityName.empty()) {
            entityName = "GameObject " + std::to_string(newValue);
        }
    }

    bool invalidSelection = false;

    if (different || invalidSelection) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        if (different) {
            entityName = "---";
        }
    }

    std::string buttonLabel = ICON_FA_CIRCLE_DOT " " + entityName + "##local_entity_" + id;
    float clearButtonFramePadding = ImGui::GetStyle().FramePadding.x / 4.0f;
    float clearButtonWidth = ImGui::CalcTextSize(ICON_FA_XMARK).x;
    float availableWidth = settings.secondColSize > 0 ? settings.secondColSize : ImGui::GetContentRegionAvail().x;
    ImVec2 inputSize = ImVec2(std::max(0.0f, availableWidth - clearButtonWidth - ImGui::GetStyle().ItemSpacing.x - clearButtonFramePadding * 2), 0);

    std::string pickerPopupId = "##ep_" + id;

    if (ImGui::Button(buttonLabel.c_str(), inputSize)) {
        if (newValue != NULL_ENTITY && sceneProject->scene->isEntityCreated(newValue)) {
            project->clearSelectedEntities(sceneProject->id);
            project->addSelectedEntity(sceneProject->id, newValue);
        } else if (!different) {
            ImGui::OpenPopup(pickerPopupId.c_str());
            memset(entityPickerSearchBuffer, 0, sizeof(entityPickerSearchBuffer));
        }
    }

    if (ImGui::IsItemHovered() && !different) {
        if (newValue != NULL_ENTITY) {
            ImGui::SetTooltip("GameObject: %s (ID: %u)", entityName.c_str(), static_cast<unsigned int>(newValue));
        } else {
            ImGui::SetTooltip("Click to select the GameObject");
        }
    }

    // Entity picker popup
    auto pickerResult = drawEntityPickerPopup(pickerPopupId, settings.entityFilter, sceneProject, false, newValue, 0, settings.excludeEntities);
    std::string pickRefusal;
    if (pickerResult.chosen && settings.entityRefusal && pickerResult.entity != NULL_ENTITY) {
        for (Entity entity : entities) {
            if (pickRefusal.empty()) pickRefusal = settings.entityRefusal(entity, pickerResult.entity);
        }
        if (!pickRefusal.empty()) Log::warn("%s: %s", label.c_str(), pickRefusal.c_str());
    }
    if (pickerResult.chosen && pickRefusal.empty()) {
        for (Entity& entity : entities) {
            cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, pickerResult.entity, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
        finishProperty = true;
    }

    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("entity", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
            const EntityPayload* entityPayload = static_cast<const EntityPayload*>(payload->Data);
            Entity droppedEntity = entityPayload->entity;
            // the id means a GameObject of this scene only
            const std::string otherScene = sameSceneDropProblem(*project, *entityPayload, sceneProject->id);
            bool excluded = std::find(settings.excludeEntities.begin(), settings.excludeEntities.end(), droppedEntity) != settings.excludeEntities.end();
            bool valid = otherScene.empty() && sceneProject->scene->isEntityCreated(droppedEntity) && !excluded;
            std::string refusal;
            if (valid && settings.entityRefusal) {
                for (Entity entity : entities) {
                    if (refusal.empty()) refusal = settings.entityRefusal(entity, droppedEntity);
                }
                valid = refusal.empty();
            }

            if (!otherScene.empty()){
                ImGui::SetTooltip("%s", otherScene.c_str());
            }else if (!refusal.empty()){
                ImGui::SetTooltip("%s", refusal.c_str());
            }else if (!valid && ImGui::IsItemHovered()){
                ImGui::SetTooltip(excluded ? "Cannot reference this GameObject here" : "Invalid GameObject");
            }

            if (payload->IsDelivery() && valid) {
                for (Entity& entity : entities) {
                    cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, droppedEntity, settings.onValueChanged);
                    submitRowCommand(sceneProject, cpType, id);
                }
                finishProperty = true;
            }
        }
        ImGui::EndDragDropTarget();
    }

    if (different || invalidSelection) {
        ImGui::PopStyleColor();
    }

    ImGui::SameLine();
    ImGui::BeginDisabled(newValue == NULL_ENTITY && !different);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
    if (ImGui::Button((ICON_FA_XMARK "##clear_local_entity_" + id).c_str())) {
        for (Entity& entity : entities) {
            cmd = new PropertyCmd<unsigned int>(project, sceneProject->id, entity, cpType, id, NULL_ENTITY, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
        finishProperty = true;
    }
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Clear GameObject reference");
    }

    ImGui::EndGroup();
}

void editor::InspectorWindow::propertyRowExternalEntity(ComponentType cpType, const std::string& id, const std::string& label, SceneProject* sceneProject, std::vector<Entity>& entities, RowSettings& settings){
    Entity* value = nullptr;
    std::map<Entity, Entity> eValue;
    std::map<Entity, uint32_t> eSceneId; // sceneId per selected entity
    bool different = false;
    unsigned int* defVal = nullptr;

    // Parse script index and property name from id (format: "scripts[N].propName")
    size_t scriptIdx = 0;
    std::string propName;
    {
        size_t bracket = id.find('[');
        size_t closeBracket = id.find(']');
        size_t dot = id.find('.', closeBracket != std::string::npos ? closeBracket : 0);
        if (bracket != std::string::npos && closeBracket != std::string::npos && dot != std::string::npos) {
            scriptIdx = std::stoul(id.substr(bracket + 1, closeBracket - bracket - 1));
            propName = id.substr(dot + 1);
        }
    }

    for (Entity& entity : entities){
        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
        defVal = static_cast<unsigned int*>(prop.def);
        eValue[entity] = *static_cast<unsigned int*>(prop.ref);

        // Read sceneId from ScriptProperty
        uint32_t sid = 0;
        ScriptComponent* sc = sceneProject->scene->findComponent<ScriptComponent>(entity);
        if (sc && scriptIdx < sc->scripts.size()) {
            for (auto& sp : sc->scripts[scriptIdx].properties) {
                if (sp.name == propName && std::holds_alternative<EntityReference>(sp.value)) {
                    sid = std::get<EntityReference>(sp.value).sceneId;
                    break;
                }
            }
        }
        eSceneId[entity] = sid;

        if (value && (*value != eValue[entity] || eSceneId[entities[0]] != sid)){
            different = true;
        }
        value = &eValue[entity];
    }

    Entity newValue = value ? *value : NULL_ENTITY;
    uint32_t currentSceneId = !entities.empty() ? eSceneId[entities[0]] : 0;
    bool defChanged = (defVal && newValue != *defVal);

    if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
        for (Entity& entity : entities){
            // Write entity and sceneId as one command so prefab propagation sees the
            // complete reference (a split write would propagate a stale sceneId).
            cmd = new PropertyCmd<EntityReference>(project, sceneProject->id, entity, cpType, id, EntityReference{*defVal, 0}, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
            finishProperty = true;
        }
    }

    ImGui::BeginGroup();

    // Resolve entity name, potentially from a different scene
    std::string entityName = "None";
    std::string sceneSuffix = "";
    Scene* resolvedScene = nullptr;

    if (newValue != NULL_ENTITY) {
        if (currentSceneId != 0) {
            SceneProject* targetSceneProject = project->getScene(currentSceneId);
            if (targetSceneProject && targetSceneProject->scene && targetSceneProject->scene->isEntityCreated(newValue)) {
                resolvedScene = targetSceneProject->scene;
                entityName = resolvedScene->getEntityName(newValue);
                if (entityName.empty()) {
                    entityName = "GameObject " + std::to_string(newValue);
                }
                sceneSuffix = " (" + targetSceneProject->name + ")";
            }
        } else if (sceneProject->scene->isEntityCreated(newValue)) {
            resolvedScene = sceneProject->scene;
            entityName = resolvedScene->getEntityName(newValue);
            if (entityName.empty()) {
                entityName = "GameObject " + std::to_string(newValue);
            }
        }
    }

    bool invalidSelection = (newValue != NULL_ENTITY && !resolvedScene);

    if (different || invalidSelection) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        if (different) {
            entityName = "---";
            sceneSuffix = "";
        } else if (invalidSelection) {
            entityName = "GameObject " + std::to_string(newValue);
            SceneProject* storedScene = (currentSceneId != 0) ? project->getScene(currentSceneId) : sceneProject;
            sceneSuffix = storedScene ? " (" + storedScene->name + ")" : "";
        }
    }

    std::string displayLabel = entityName + sceneSuffix;
    std::string buttonLabel = ICON_FA_CIRCLE_DOT " " + displayLabel + "##ext_entity_" + id;
    float clearButtonFramePadding = ImGui::GetStyle().FramePadding.x / 4.0f;
    float clearButtonWidth = ImGui::CalcTextSize(ICON_FA_XMARK).x;
    ImVec2 inputSize = ImVec2(ImGui::GetContentRegionAvail().x - clearButtonWidth - ImGui::GetStyle().ItemSpacing.x - clearButtonFramePadding * 2, 0);
    // S106 R114: room for Pick in Scene
    inputSize.x -= ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;

    // Tint button color to differentiate ExternalEntity from LocalEntity
    ImGui::PushStyleColor(ImGuiCol_Button, Theme::Colors::ExtEntityButton);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::Colors::ExtEntityButtonHovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Theme::Colors::ExtEntityButtonActive);

    std::string extPickerPopupId = "##ep_ext_" + id;

    if (ImGui::Button(buttonLabel.c_str(), inputSize)) {
        if (resolvedScene && newValue != NULL_ENTITY) {
            uint32_t selectSceneId = (currentSceneId != 0) ? currentSceneId : sceneProject->id;
            project->clearSelectedEntities(selectSceneId);
            project->addSelectedEntity(selectSceneId, newValue);
        } else if (!different) {
            ImGui::OpenPopup(extPickerPopupId.c_str());
            memset(entityPickerSearchBuffer, 0, sizeof(entityPickerSearchBuffer));
        }
    }
    ImGui::PopStyleColor(3);

    if (ImGui::IsItemHovered() && !different) {
        if (newValue != NULL_ENTITY) {
            std::string tipSceneName = sceneProject->name;
            uint32_t tipSceneId = sceneProject->id;
            if (currentSceneId != 0) {
                SceneProject* tipScene = project->getScene(currentSceneId);
                if (tipScene) {
                    tipSceneName = tipScene->name;
                    tipSceneId = currentSceneId;
                }
            }
            ImGui::SetTooltip("GameObject: %s (ID: %u)\nScene: %s (ID: %u)",
                entityName.c_str(), static_cast<unsigned int>(newValue),
                tipSceneName.c_str(), static_cast<unsigned int>(tipSceneId));
        } else {
            ImGui::SetTooltip("Click to select the GameObject");
        }
    }

    // Entity picker popup
    auto extPickerResult = drawEntityPickerPopup(extPickerPopupId, settings.entityFilter, sceneProject, true, newValue, currentSceneId);
    if (extPickerResult.chosen) {
        for (Entity& entity : entities) {
            cmd = new PropertyCmd<EntityReference>(project, sceneProject->id, entity, cpType, id, EntityReference{extPickerResult.entity, extPickerResult.sceneId}, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
        finishProperty = true;
    }

    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("entity", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
            const EntityPayload* entityPayload = static_cast<const EntityPayload*>(payload->Data);
            Entity droppedEntity = entityPayload->entity;
            uint32_t droppedSceneId = payloadSceneId(*entityPayload, project->getSelectedSceneId());

            // a scene loaded with this one (its parents, children and siblings), else the
            // reference would find nothing when the game runs
            const std::string problem = referenceDropProblem(*project, *entityPayload, sceneProject->id);
            const bool valid = problem.empty();

            // Determine sceneId to store: 0 if same scene, source scene ID if cross-scene
            uint32_t storedSceneId = (droppedSceneId != sceneProject->id) ? droppedSceneId : 0;

            if (!valid){
                ImGui::SetTooltip("%s", problem.c_str());
            }

            if (payload->IsDelivery() && valid) {
                for (Entity& entity : entities) {
                    cmd = new PropertyCmd<EntityReference>(project, sceneProject->id, entity, cpType, id, EntityReference{droppedEntity, storedSceneId}, settings.onValueChanged);
                    submitRowCommand(sceneProject, cpType, id);
                }
                finishProperty = true;
            }
        }
        ImGui::EndDragDropTarget();
    }

    if (different || invalidSelection) {
        ImGui::PopStyleColor();
    }

    // S106 R114: Pick in Scene rings the GameObjects the reference takes, a click assigns one
    if (!propName.empty()) {
        ImGui::SameLine();
        drawPickInSceneButton(project, sceneProject, entities, static_cast<uint32_t>(scriptIdx), propName, -1);
    }

    ImGui::SameLine();
    ImGui::BeginDisabled(newValue == NULL_ENTITY && !different);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
    if (ImGui::Button((ICON_FA_XMARK "##clear_ext_entity_" + id).c_str())) {
        for (Entity& entity : entities) {
            cmd = new PropertyCmd<EntityReference>(project, sceneProject->id, entity, cpType, id, EntityReference{NULL_ENTITY, 0}, settings.onValueChanged);
            submitRowCommand(sceneProject, cpType, id);
        }
        finishProperty = true;
    }
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Clear GameObject reference");
    }

    ImGui::EndGroup();
}
