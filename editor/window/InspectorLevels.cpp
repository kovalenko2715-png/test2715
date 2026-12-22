// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Levels in the Inspector (docs/specs/S106-level-design.md R57, R65, R116): a Level's and a Level
// World's reflected rows (the layout's own rows hide when the layout does not use them, through the
// reflection's visibleIf), then what reflection cannot give: a Level's neighbours, read-only, a
// click selecting one; and a Level World's Create Level, one undo step.

#include "InspectorWindow.h"

#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "level/LevelQueries.h"
#include "tilemap/LevelEdit.h"
#include "util/UIProbe.h"

#include "imgui.h"

#include <cstdio>
#include <string>

using namespace jasperengine;

void editor::InspectorWindow::drawLevelComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities) {
    drawDefaultComponent(cpType, sceneProject, entities);
    drawLevelCheckButton(sceneProject, entities);
    if (entities.size() != 1) return;
    Scene* scene = sceneProject->scene;
    const Entity level = entities[0];
    separatorText("Neighbours");
    if (levels::worldOf(scene, level) == NULL_ENTITY) {
        ImGui::TextDisabled("None: this Level is not in a Level World.");
        return;
    }
    const std::vector<levels::LevelNeighbourOf> neighbours = levels::neighboursOf(scene, level);
    if (neighbours.empty()) {
        ImGui::TextDisabled("None: no Level of its Level World touches it at its depth, or above or below it.");
        return;
    }
    // computed from the rectangles, never saved (R57): a click selects the neighbour
    for (size_t i = 0; i < neighbours.size(); i++) {
        const levels::LevelNeighbourOf& neighbour = neighbours[i];
        const std::string name = scene->getEntityName(neighbour.level);
        char span[96] = "";
        if (neighbour.from != neighbour.to) std::snprintf(span, sizeof(span), "  %g to %g", neighbour.from, neighbour.to);
        const std::string label = std::string(levels::sideName(neighbour.side)) + "  " + name + span + "##neighbour" + std::to_string(i);
        if (ImGui::Selectable(label.c_str(), false)) project->setSelectedEntity(sceneProject->id, neighbour.level);
        if (UIProbe::enabled()) UIProbe::item("level.neighbour." + name);
        ImGui::SetItemTooltip("Select %s", name.c_str());
    }
}

void editor::InspectorWindow::drawLevelWorldComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities) {
    drawDefaultComponent(cpType, sceneProject, entities);
    drawLevelCheckButton(sceneProject, entities);
    if (entities.size() != 1) return;
    const Entity world = entities[0];
    const size_t count = levels::levelsOf(sceneProject->scene, world).size();
    ImGui::TextDisabled("%zu Level%s", count, count == 1 ? "" : "s");
    // R65: a Level of the last one's size beside it, by the layout's rule (the Scene view's "+" too)
    const bool playing = sceneProject->playState != ScenePlayState::STOPPED;
    if (playing) ImGui::BeginDisabled();
    if (ImGui::Button("Create Level")) leveledit::createLevelFromMenu(project, sceneProject->id, world, false);
    if (UIProbe::enabled()) UIProbe::item("levelWorld.createLevel");
    if (playing) ImGui::EndDisabled();
    ImGui::SetItemTooltip("A Level of the last Level's size beside it (the Cell Size in a Grid World); one undo step");
}
