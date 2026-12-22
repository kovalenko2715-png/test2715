// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/import/MapImportDialog.h"

#include "Out.h"
#include "Project.h"
#include "window/EditorModal.h"
#include "Theme.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace jasperengine::editor::tilemapimport {

    namespace {

        constexpr const char* kImportTitle = "Import Map###MapImportDialog";

        void copyText(char* buffer, size_t size, const std::string& text) {
            std::snprintf(buffer, size, "%s", text.c_str());
        }

    }

    MapImportDialog& MapImportDialog::get() {
        static MapImportDialog dialog;
        return dialog;
    }

    void MapImportDialog::open(Project* projectIn, uint32_t sceneIdIn, const std::string& mapFile, Entity parentIn) {
        project = projectIn;
        sceneId = sceneIdIn;
        parent = parentIn;
        file = mapFile;
        opening = true;
        plan = ImportPlan();
        report = MapImportReport();
        problem = ImportProblem();
        optionsKey.clear();
        mapping.clear();
        levelNames.clear();
        linked = false;
        level = 0;
        levelsAsPrefabs = false;
        autoLayers = 0;
        tilesetsDir[0] = '\0';
        std::vector<ImportProblem> problems;
        const fs::path absolute = fs::path(mapFile).is_absolute() ? fs::path(mapFile) : project->getProjectPath() / mapFile;
        file = absolute.lexically_normal().generic_string();
        loaded = loadPlan(project, absolute, plan, problems);
        loadError = loaded ? std::string() : problems.empty() ? std::string("the map could not be read") : problems.front().message;
        if (!loaded) return;
        for (const ImportLevel& l : plan.levels) levelNames.push_back(l.name);
        // the last import's options (R143) as the starting point
        const MapImportMeta meta = readImportMeta(project, absolute);
        if (meta.found) {
            linked = meta.linked;
            levelsAsPrefabs = meta.levels == LevelsAs::Prefabs;
            autoLayers = meta.autoLayers == MapAutoLayers::Rules ? 1 : 0;
            copyText(tilesetsDir, sizeof(tilesetsDir), meta.tilesetsDir);
            const auto at = std::find(levelNames.begin(), levelNames.end(), meta.level);
            level = meta.level.empty() || at == levelNames.end() ? 0 : static_cast<int>(at - levelNames.begin()) + 1;
        }
        refresh();
    }

    MapImportOptions MapImportDialog::options() const {
        MapImportOptions o;
        o.project = project;
        o.sceneId = sceneId;
        o.parent = parent;
        o.mapFile = fs::path(file);
        o.linked = linked;
        o.levels = levelsAsPrefabs ? LevelsAs::Prefabs : LevelsAs::Scene;
        o.autoLayers = autoLayers == 1 ? MapAutoLayers::Rules : MapAutoLayers::Baked;
        if (level > 0 && static_cast<size_t>(level) <= levelNames.size()) o.level = levelNames[static_cast<size_t>(level - 1)];
        if (tilesetsDir[0] != '\0') o.tilesetsDir = (project->getProjectPath() / tilesetsDir).lexically_normal();
        for (const MappingRow& row : mapping) {
            if (row.prefab[0] != '\0') o.prefabs[row.identifier] = row.prefab;
        }
        return o;
    }

    // the report again when an option changed (R82: it always matches what Import makes)
    void MapImportDialog::refresh() {
        if (!loaded || !project) return;
        const MapImportOptions o = options();
        std::string key = std::to_string(o.linked) + "|" + std::to_string(static_cast<int>(o.levels)) + "|" + std::to_string(static_cast<int>(o.autoLayers)) + "|" + o.level +
                          "|" + o.tilesetsDir.generic_string();
        for (const auto& [identifier, prefab] : o.prefabs) key += "|" + identifier + "=" + prefab;
        if (key == optionsKey) return;
        optionsKey = key;
        problem = ImportProblem();
        report = previewMapImport(plan, o, &problem);
        // the mapping table follows the identifiers of the levels chosen, keeping what was typed
        std::vector<MappingRow> rows;
        for (const PrefabChoice& choice : report.prefabs) {
            MappingRow row;
            row.identifier = choice.identifier;
            for (const MappingRow& old : mapping) {
                if (old.identifier == choice.identifier) copyText(row.prefab, sizeof(row.prefab), old.prefab);
            }
            rows.push_back(row);
        }
        if (!problem.message.empty()) return;   // keep the rows: the one at fault stays editable
        mapping = std::move(rows);
    }

    void MapImportDialog::drawReport() {
        std::string summary;
        if (report.format == "ldtk") {
            summary = std::to_string(report.levels.size()) + " Level(s)";
            if (!report.worlds.empty()) summary += " in " + std::to_string(report.worlds.size()) + " Level World(s)";
        } else {
            summary = std::to_string(report.grids.size()) + " Grid(s)";
        }
        // every kind the import makes is counted (R82), the layers too
        size_t layers = 0;
        for (const MapImportReport::Level& level : report.levels) layers += level.layers.size();
        for (const ImportReport::Grid& grid : report.grids) layers += grid.layers.size();
        summary += ", " + std::to_string(layers) + " layer(s), " + std::to_string(report.tilesets.size()) + " tileset(s), " + std::to_string(report.ruleAssets.size()) + " Tile Rules, " +
                   std::to_string(report.objects) + " object(s), " + std::to_string(report.tiles) + " tile(s), " + std::to_string(report.values) + " value cell(s), " +
                   std::to_string(report.bakedTiles) + " baked tile(s); " + std::to_string(report.notImported.size()) + " item(s) not imported";
        EditorModal::message(summary);
        ImGui::TextWrapped("%s", summary.c_str());
        if (ImGui::TreeNode("Will Create")) {
            for (const MapImportReport::World& world : report.worlds) ImGui::BulletText("Level World %s (%s): %d Level(s)", world.name.c_str(), world.layout.c_str(), world.levels);
            for (const MapImportReport::Level& l : report.levels) {
                std::string layers;
                for (const auto& [name, kind] : l.layers) layers += (layers.empty() ? "" : ", ") + name + " (" + kind + ")";
                ImGui::BulletText("Level %s: %s", l.name.c_str(), layers.c_str());
            }
            for (const ImportReport::Grid& grid : report.grids) ImGui::BulletText("Grid %s: %d layer(s)", grid.name.c_str(), static_cast<int>(grid.layers.size()));
            for (const ImportReport::Tileset& tileset : report.tilesets) ImGui::BulletText("Tileset %s (%s)", tileset.name.c_str(), tileset.file.c_str());
            for (const MapImportReport::RuleAsset& rules : report.ruleAssets) {
                ImGui::BulletText("Tile Rules %s (%s): %d value(s), %d rule layer(s)", rules.name.c_str(), rules.file.c_str(), rules.values, rules.ruleLayers);
                for (const std::string& layer : rules.inexactLayers) ImGui::TextDisabled("    %s: its art can differ from the file's (random or noise rules)", layer.c_str());
            }
            for (const MapImportReport::File& f : report.files) {
                if (f.action != "keep") ImGui::BulletText("%s %s (%s)", f.kind.c_str(), f.path.c_str(), f.action.c_str());
            }
            ImGui::TreePop();
        }
        if (!report.notImported.empty() && ImGui::TreeNode("Not Imported")) {
            for (const ImportNote& note : report.notImported) {
                ImGui::BulletText("%s %s: %s%s", note.kind.c_str(), note.name.c_str(), note.reason.c_str(), note.count > 1 ? (" (x" + std::to_string(note.count) + ")").c_str() : "");
            }
            ImGui::TreePop();
        }
        for (const std::string& warning : report.warnings) ImGui::TextColored(Theme::Colors::WarningText, "%s", warning.c_str());
    }

    void MapImportDialog::show() {
        if (opening) {
            ImGui::OpenPopup(kImportTitle);
            opening = false;
        }
        if (!EditorModal::begin(kImportTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::TextUnformatted(("Import " + fs::path(file).filename().generic_string()).c_str());
        ImGui::Separator();
        bool canImport = loaded;
        if (!loaded) {
            EditorModal::error(loadError);
            ImGui::TextColored(Theme::Colors::WarningText, "%s", loadError.c_str());
        } else {
            EditorModal::checkbox("Linked", "linked", &linked);
            ImGui::SetItemTooltip("The map re-imports when the file changes; what the file owns is read-only meanwhile");
            if (plan.format == "ldtk") {
                std::vector<std::string> levelOptions{"All Levels"};
                levelOptions.insert(levelOptions.end(), levelNames.begin(), levelNames.end());
                EditorModal::combo("Levels", "level", &level, levelOptions);
                EditorModal::checkbox("Levels as Prefabs", "levels_as_prefabs", &levelsAsPrefabs);
                ImGui::SetItemTooltip("Each Level a prefab beside the scene, placed as its instance");
                EditorModal::combo("Auto-layers", "auto_layers", &autoLayers, {"Baked", "Rules"});
                ImGui::SetItemTooltip("Baked: the file's tiles as they are. Rules: its rules as Tile Rules, so the art is generated");
            }
            EditorModal::inputTextWithHint("Tilesets Folder", "tilesets_dir", "next to the map", tilesetsDir, sizeof(tilesetsDir));
            if (!mapping.empty() && ImGui::BeginTable("##mapimport_mapping", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn("Object");
                ImGui::TableSetupColumn("Prefab", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();
                for (MappingRow& row : mapping) {
                    std::string hint;
                    for (const PrefabChoice& choice : report.prefabs) {
                        if (choice.identifier != row.identifier) continue;
                        hint = choice.from == "generated" ? "generate " + choice.prefab + (choice.scriptExists ? "" : " and " + choice.script) : choice.prefab;
                    }
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(row.identifier.c_str());
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(360.0f);
                    const std::string label = "##prefab_" + row.identifier;
                    const std::string name = "prefab." + row.identifier;
                    EditorModal::inputTextWithHint(label.c_str(), name.c_str(), hint.c_str(), row.prefab, sizeof(row.prefab));
                }
                ImGui::EndTable();
            }
            refresh();
            std::string why;
            if (linked && levelsAsPrefabs) why = "Levels as Prefabs cannot be linked: turn one of them off";
            else if (!problem.message.empty()) why = problem.message + (problem.fix.empty() ? std::string() : " (" + problem.fix + ")");
            if (!why.empty()) {
                EditorModal::error(why);
                ImGui::TextColored(Theme::Colors::WarningText, "%s", why.c_str());
                canImport = false;
            }
            ImGui::Separator();
            drawReport();
        }
        ImGui::Separator();
        ImGui::BeginDisabled(!canImport);
        if (EditorModal::button("Import", "ok")) {
            const MapImportResult result = applyMapImport(plan, options());
            if (!result.ok) {
                problem = result.problem;
                Out::error("Import %s: %s", fs::path(file).filename().generic_string().c_str(), result.problem.message.c_str());
            } else {
                if (result.root != NULL_ENTITY) project->setSelectedEntity(sceneId, result.root);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (EditorModal::button("Cancel", "cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

}
