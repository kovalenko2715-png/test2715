// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/CreateTilemap.h"

#include "Out.h"
#include "Project.h"
#include "Theme.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/PropertyCmd.h"
#include "command/type/WriteFilesCmd.h"
#include "math/Vector2.h"
#include "sprite/SpriteSheetBuilder.h"
#include "sprite/SpriteSheetSources.h"
#include "tilemap/RuleTilemapCreate.h"
#include "tilemap/TileRuleTemplates.h"
#include "tilemap/TileRulesEdit.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilemapSceneTools.h"
#include "tilemap/TilesetEdit.h"
#include "tilemap/TilesetPool.h"
#include "util/FileUtils.h"
#include "util/ProjectFileWrites.h"
#include "util/Util.h"
#include "window/EditorModal.h"

#include "imgui.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numeric>
#include <sstream>
#include <system_error>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::createtilemap {

namespace fs = std::filesystem;
using namespace jasperengine::editor::tilemap;

    constexpr const char* kCreateTitle = "Create Tilemap###CreateTilemap";
    constexpr const char* kChooseTitle = "Choose Tileset###ChooseTileset";

    // the .tileset beside a texture, when it slices that texture: its document and the source's id
    bool readTextureTileset(Project& project, const std::string& texture, TilesetData& data, int& sourceId) {
        const fs::path absolute = project.resolveAssetPath(tilesetPathForTexture(texture));
        std::error_code ec;
        if (!fs::exists(absolute, ec)) return false;
        std::ifstream file(absolute, std::ios::binary);
        std::stringstream text;
        text << file.rdbuf();
        std::vector<TilesetProblem> problems;
        if (!tileset::parse(text.str(), data, problems)) return false;
        for (const TilesetSource& source : data.sources) {
            if (source.kind == TilesetSourceKind::Texture && source.asset.path == texture) {
                sourceId = source.id;
                return true;
            }
        }
        return false;
    }

    // R94: the template a choice of the dialog names; false for None
    bool chosenRuleTemplate(int choice, RuleTemplate& out) {
        const std::vector<std::string>& choices = ruleTemplateChoices();
        if (choice <= 0 || choice >= (int)choices.size()) return false;
        return parseRuleTemplate(choices[(size_t)choice], out);
    }

    // the first rule layer's tileset of a Tile Rules asset ("" when none has one)
    std::string firstRuleTileset(const TileRulesData& data) {
        for (const TileRuleLayer& layer : data.layers) {
            if (!layer.tileset.path.empty()) return layer.tileset.path;
        }
        return std::string();
    }

    // a texture source's tile size (0 in the source: the tileset's)
    void sourceTileSize(const TilesetData& data, int sourceId, int& width, int& height) {
        for (const TilesetSource& source : data.sources) {
            if (source.id != sourceId) continue;
            width = source.tileWidth > 0 ? source.tileWidth : data.tileWidth;
            height = source.tileHeight > 0 ? source.tileHeight : data.tileHeight;
        }
    }

}

namespace jasperengine::editor::tilemap {

namespace fs = std::filesystem;

const std::vector<std::string>& ruleTemplateChoices() {
    static const std::vector<std::string> choices = {"None", ruleTemplateName(RuleTemplate::Blob47), ruleTemplateName(RuleTemplate::Blob47Godot),
                                                     ruleTemplateName(RuleTemplate::Sides16), ruleTemplateName(RuleTemplate::Block3x3)};
    return choices;
}

std::string newTileRulesPathFor(Project& project, const std::string& tileset) {
    const fs::path stored = FileUtils::pathFromUtf8(tileset);
    const fs::path directory = stored.parent_path();
    const std::string stem = FileUtils::pathToUtf8(stored.stem());
    fs::path candidate = directory / FileUtils::pathFromUtf8(stem + ".tilerules");
    std::error_code ec;
    for (int n = 2; fs::exists(project.resolveAssetPath(candidate), ec); n++) candidate = directory / FileUtils::pathFromUtf8(stem + " " + std::to_string(n) + ".tilerules");
    return candidate.generic_string();
}

TileSizeGuess guessTileSize(int imageWidth, int imageHeight, int gridCellWidth, int gridCellHeight, int nameCellWidth, int nameCellHeight) {
    TileSizeGuess guess;
    if (gridCellWidth > 0 && gridCellHeight > 0) {
        guess = TileSizeGuess{gridCellWidth, gridCellHeight, "sprite_mode"};
    } else if (nameCellWidth > 0 && nameCellHeight > 0) {
        guess = TileSizeGuess{nameCellWidth, nameCellHeight, "file_name"};
    } else if (imageWidth > 0 && imageHeight > 0 && (imageWidth % 16 != 0 || imageHeight % 16 != 0)) {
        const int side = std::gcd(imageWidth, imageHeight);
        guess = TileSizeGuess{side, side, "image"};
    }
    return guess;
}

bool isTileSheet(Project& project, const std::string& texturePath) {
    // asked every frame a drag hovers the Scene view: one answer per drag
    static std::string cachedPath;
    static bool cachedAnswer = false;
    static int cachedFrame = -2;
    const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0;
    if (texturePath == cachedPath && frame - cachedFrame <= 1) {
        cachedFrame = frame;
        return cachedAnswer;
    }
    int width = 0, height = 0;
    bool sheet = SpriteSheetSources::parseCellSize(texturePath, width, height);
    if (!sheet) sheet = sprite::textureSheetSettings(project.resolveAssetPath(texturePath)).settings.mode == TextureSpriteMode::GRID;
    if (!sheet) {
        std::error_code ec;
        sheet = fs::exists(project.resolveAssetPath(tilesetPathForTexture(texturePath)), ec);
    }
    cachedPath = texturePath;
    cachedAnswer = sheet;
    cachedFrame = frame;
    return sheet;
}

std::vector<std::string> projectTilesets(Project& project) {
    std::vector<std::string> out;
    const fs::path root = project.getAssetsPath();
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
        if (ec) break;
        const fs::path& path = it->path();
        // hidden folders hold caches and version control, never assets
        if (it->is_directory(ec) && path.filename().string().starts_with(".")) {
            it.disable_recursion_pending();
            continue;
        }
        if (Util::isTilesetFile(path.string())) out.push_back(project.normalizeToAssetsRelative(path).generic_string());
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool createTilemap(Project* project, uint32_t sceneId, const CreateTilemapRequest& request, CreateTilemapResult& result, std::string& error) {
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene) {
        error = "The scene it was dropped on is no longer open";
        return false;
    }
    if (request.tileWidth < 1 || request.tileHeight < 1) {
        error = "The tile size must be at least 1 x 1 pixels";
        return false;
    }

    // the tileset: the dropped one, or the texture's own <texture>.tileset, made or re-sliced; a
    // dropped .tilerules brings its own (its rule layers')
    std::shared_ptr<TilesetData> document;
    fs::path absolute;
    std::shared_ptr<const TileRulesData> rulesDocument;
    if (request.kind == TilemapSourceKind::TileRules) {
        RuleTilemapRequest probe;
        probe.tileRules = request.source;
        if (!(rulesDocument = ruleTilemapAsset(probe, error))) return false;
        result.tileset = createtilemap::firstRuleTileset(*rulesDocument);
        result.tileRules = request.source;
    } else if (request.kind == TilemapSourceKind::Tileset) {
        result.tileset = request.source;
        if (!TilesetPool::get(request.source)) {
            error = request.source + ": " + TilesetPool::lastError(request.source);
            return false;
        }
    } else {
        result.tileset = tilesetPathForTexture(request.source);
        absolute = project->resolveAssetPath(result.tileset);
        TilesetPagePixels pages;
        const PixelImage* image = pages.get(request.source);
        if (!image) {
            error = "Can't read " + request.source + ": " + pages.lastError();
            return false;
        }
        if (request.tileWidth > image->width() || request.tileHeight > image->height()) {
            error = "A " + std::to_string(request.tileWidth) + " x " + std::to_string(request.tileHeight) + " tile is larger than the " +
                    std::to_string(image->width()) + " x " + std::to_string(image->height()) + " image: use a smaller tile size";
            return false;
        }
        TextureSlicing slicing;
        slicing.tileWidth = request.tileWidth;
        slicing.tileHeight = request.tileHeight;
        // every cell of the sheet a tile, as edit_tilemap's slice: ids follow the sheet's reading order
        slicing.skipEmpty = false;
        auto data = std::make_shared<TilesetData>();
        int sourceId = -1;
        PixelProblem problem;
        if (createtilemap::readTextureTileset(*project, request.source, *data, sourceId)) {
            int width = 0, height = 0;
            createtilemap::sourceTileSize(*data, sourceId, width, height);
            if (width != request.tileWidth || height != request.tileHeight) {
                ResliceReport report;
                if (!resliceTexture(*data, sourceId, slicing, *image, report, problem)) {
                    error = problem.message;
                    return false;
                }
                if (data->sources.size() == 1) {
                    data->tileWidth = request.tileWidth;
                    data->tileHeight = request.tileHeight;
                }
                document = data;
            }
        } else {
            *data = TilesetData{};
            if (!createFromTexture(fs::path(request.source).stem().generic_string(), AssetRef(request.source), slicing, *image, *data, problem)) {
                error = problem.message;
                return false;
            }
            document = data;
        }
    }

    // R94: a template chosen: a new .tilerules beside the tileset, one value "Solid" and the template's rules
    std::shared_ptr<TileRulesData> newRules;
    RuleTemplate chosen = RuleTemplate::Block3x3;
    if (request.kind != TilemapSourceKind::TileRules && createtilemap::chosenRuleTemplate(request.ruleTemplate, chosen)) {
        std::shared_ptr<const TilesetData> sheet = document;
        if (!sheet) {
            const std::shared_ptr<const TilesetRuntime> runtime = TilesetPool::get(result.tileset);
            if (runtime) sheet = runtime->data;
        }
        if (!sheet) {
            error = result.tileset + ": " + TilesetPool::lastError(result.tileset);
            return false;
        }
        result.tileRules = newTileRulesPathFor(*project, result.tileset);
        newRules = std::make_shared<TileRulesData>(newTileRules(FileUtils::pathToUtf8(FileUtils::pathFromUtf8(result.tileRules).stem()),
                                                                project->makeAssetRef(result.tileset, AssetPathBase::Assets)));
        RuleTemplateOptions options;
        options.kind = chosen;
        options.originTile = request.originTile;
        options.value = newRules->findValueByName("Solid");
        std::vector<TilesetProblem> problems;
        if (!applyRuleTemplate(*newRules, 0, "Ground", *sheet, options, []() { return tilerules::randomSalt(); }, problems)) {
            error = "The " + std::string(ruleTemplateName(chosen)) + " template does not fit from tile " + std::to_string(request.originTile) +
                    (problems.empty() ? std::string() : ": " + problems.front().message) + ". Choose the Origin Tile of the block's top-left tile";
            return false;
        }
        rulesDocument = newRules;
    }

    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    const auto rollback = [&]() {
        while (history->position() > mark && history->canUndo() && history->undo()) {}
        history->freeRedo();
    };
    const auto add = [&](Command* command, const char* what) {
        if (history->addCommandNoMerge(command)) return true;
        error = std::string("The editor could not ") + what;
        rollback();
        return false;
    };

    if (document) {
        // the file and its image's import settings in the same step as the GameObjects
        auto write = std::make_unique<WriteFilesCmd>(
            std::vector<WriteFilesCmd::Item>{tilesetFileItem(project, absolute, *document)},
            [project](const std::vector<fs::path>& changed) {
                ProjectFileWrites::filesWritten(project, changed);
                for (const fs::path& path : changed) TilesetPool::invalidate(path.generic_string());
            });
        write->setName("Create Tileset " + absolute.filename().generic_string());
        std::vector<std::string> notes;
        std::vector<std::unique_ptr<Command>> imports = sourceImageImportCommands(project, absolute, *document, notes);
        if (!add(write.release(), "write the tileset file")) return false;
        for (std::unique_ptr<Command>& command : imports) {
            if (!add(command.release(), "set the tile sheet's import settings")) return false;
        }
        for (const std::string& note : notes) Out::info("%s", note.c_str());
        TilesetPool::set(result.tileset, document);
        result.tilesetWritten = true;
    }

    if (rulesDocument) {
        // a Grid, its Values layer, a Rule layer per rule layer and the Values collider, in this step
        RuleTilemapRequest rules;
        rules.tileRules = result.tileRules;
        rules.document = newRules;
        rules.parent = request.parent;
        const double ppu = (double)std::max(1, project->getPixelsPerUnit());
        rules.cellWidth = request.tileWidth / ppu;
        rules.cellHeight = request.tileHeight / ppu;
        RuleTilemapResult made;
        std::string kind, why;
        if (!addRuleTilemap(project, sceneId, rules, made, kind, why)) {
            error = why;
            rollback();
            return false;
        }
        for (const std::string& warning : made.warnings) Out::warning("Create Tilemap: %s", warning.c_str());
        result.grid = made.grid;
        result.layer = made.values;
        result.ruleLayers = made.ruleLayers;
        result.collider = made.collider;
        result.firstValue = made.firstValue;
        result.tileRulesWritten = newRules != nullptr;
        history->groupSince(mark, "Create Tilemap");
        project->setSelectedEntity(sceneId, result.layer);
        TilemapTools& tools = TilemapTools::get();
        tools.setActiveLayer(sceneId, result.layer);
        // the brushes paint the first colliding value at once (O1: two strokes make a level)
        tools.brush().value = result.firstValue > 0 ? result.firstValue : -1;
        return true;
    }

    auto* gridCmd = new CreateEntityCmd(project, sceneId, "Grid", EntityCreationType::TILEMAP_GRID, request.parent, false);
    if (!add(gridCmd, "create the Grid")) return false;
    result.grid = gridCmd->getEntity();
    const float ppu = (float)std::max(1, project->getPixelsPerUnit());
    auto* gridProps = new MultiPropertyCmd();
    gridProps->addPropertyCmd<Vector2>(project, sceneId, result.grid, ComponentType::GridComponent, "cellSize",
                                       Vector2((float)request.tileWidth / ppu, (float)request.tileHeight / ppu));
    if (!add(gridProps, "set the Grid's cell size")) return false;

    auto* layerCmd = new CreateEntityCmd(project, sceneId, "Tilemap", EntityCreationType::TILEMAP_LAYER, result.grid, false);
    if (!add(layerCmd, "create the layer")) return false;
    result.layer = layerCmd->getEntity();
    auto* layerProps = new MultiPropertyCmd();
    layerProps->addPropertyCmd<std::string>(project, sceneId, result.layer, ComponentType::TilemapLayerComponent, "tileset", result.tileset);
    if (!add(layerProps, "give the layer its tileset")) return false;

    history->groupSince(mark, "Create Tilemap");
    project->setSelectedEntity(sceneId, result.layer);
    TilemapTools::get().setActiveLayer(sceneId, result.layer);
    return true;
}

// ---- the dialog

CreateTilemapDialog& CreateTilemapDialog::get() {
    static CreateTilemapDialog dialog;
    return dialog;
}

void CreateTilemapDialog::open(Project* target, uint32_t scene, const std::string& source, Entity parent) {
    project = target;
    sceneId = scene;
    request = CreateTilemapRequest();
    request.source = source;
    request.parent = parent;
    imageWidth = imageHeight = 0;
    existingWidth = existingHeight = 0;
    error.clear();
    rulesSummary.clear();
    if (Util::isTileRulesFile(source)) {
        // S106 R94: the asset's own tilemap; the cell from its first rule layer's tileset
        request.kind = TilemapSourceKind::TileRules;
        sizeFrom = "the default";
        RuleTilemapRequest probe;
        probe.tileRules = source;
        if (const std::shared_ptr<const TileRulesData> data = ruleTilemapAsset(probe, error)) {
            std::string layers;
            for (const TileRuleLayer& layer : data->layers) layers += (layers.empty() ? "" : ", ") + layer.name;
            rulesSummary = std::to_string(data->values.size()) + " value(s); rule layers: " + (layers.empty() ? std::string("none") : layers);
            const std::string tileset = createtilemap::firstRuleTileset(*data);
            if (const std::shared_ptr<const TilesetRuntime> runtime = tileset.empty() ? nullptr : TilesetPool::get(tileset)) {
                request.tileWidth = runtime->data->tileWidth;
                request.tileHeight = runtime->data->tileHeight;
                sizeFrom = "its rule layer's tileset";
            }
        }
    } else if (Util::isTilesetFile(source)) {
        request.kind = TilemapSourceKind::Tileset;
        if (const std::shared_ptr<const TilesetRuntime> tileset = TilesetPool::get(source)) {
            request.tileWidth = tileset->data->tileWidth;
            request.tileHeight = tileset->data->tileHeight;
            sizeFrom = "the tileset";
        } else {
            error = source + ": " + TilesetPool::lastError(source);
            sizeFrom = "the default";
        }
    } else {
        request.kind = TilemapSourceKind::Texture;
        TilesetPagePixels pages;
        if (const PixelImage* image = pages.get(source)) {
            imageWidth = image->width();
            imageHeight = image->height();
        } else {
            error = "Can't read " + source + ": " + pages.lastError();
        }
        const sprite::TextureSheetInfo info = sprite::textureSheetSettings(project->resolveAssetPath(source));
        int gridWidth = 0, gridHeight = 0, nameWidth = 0, nameHeight = 0;
        // the meta's Sprite Mode (textureSheetSettings also answers a name@WxH grid, read below)
        if (info.source == sprite::TextureSheetInfo::Source::Meta && info.settings.mode == TextureSpriteMode::GRID) {
            gridWidth = info.settings.grid.cellWidth;
            gridHeight = info.settings.grid.cellHeight;
        }
        SpriteSheetSources::parseCellSize(source, nameWidth, nameHeight);
        const TileSizeGuess guess = guessTileSize(imageWidth, imageHeight, gridWidth, gridHeight, nameWidth, nameHeight);
        request.tileWidth = guess.width;
        request.tileHeight = guess.height;
        const std::string from = guess.from;
        sizeFrom = from == "sprite_mode" ? "the Sprite Mode's grid" : from == "file_name" ? "the file name" : from == "image" ? "the image's size" : "the default";
        // a tileset made from this sheet before keeps its slicing unless the size is changed here
        TilesetData data;
        int sourceId = -1;
        if (createtilemap::readTextureTileset(*project, source, data, sourceId)) {
            createtilemap::sourceTileSize(data, sourceId, existingWidth, existingHeight);
            request.tileWidth = existingWidth;
            request.tileHeight = existingHeight;
            sizeFrom = "its tileset";
        }
    }
    opening = true;
}

void CreateTilemapDialog::chooseTileset(Project* target, uint32_t scene, Entity layer, std::vector<std::string> tilesets) {
    project = target;
    chooseScene = scene;
    chooseLayer = layer;
    chooseList = std::move(tilesets);
    chooseIndex = 0;
    choosingOpen = true;
}

void CreateTilemapDialog::drawSource() {
    const bool texture = request.kind == TilemapSourceKind::Texture;
    std::string text = std::string(texture ? "Tile sheet: " : request.kind == TilemapSourceKind::TileRules ? "Tile Rules: " : "Tileset: ") + request.source;
    if (texture && imageWidth > 0) text += " (" + std::to_string(imageWidth) + " x " + std::to_string(imageHeight) + " pixels)";
    EditorModal::message(text);
    ImGui::TextUnformatted(text.c_str());
}

void CreateTilemapDialog::drawTileSize() {
    ImGui::SetNextItemWidth(Theme::dpi(120.0f));
    EditorModal::inputInt("Tile Width", "tile_width", &request.tileWidth);
    ImGui::SetNextItemWidth(Theme::dpi(120.0f));
    EditorModal::inputInt("Tile Height", "tile_height", &request.tileHeight);
    request.tileWidth = std::max(request.tileWidth, 1);
    request.tileHeight = std::max(request.tileHeight, 1);
    ImGui::TextDisabled("From %s", sizeFrom.c_str());
    if (request.kind != TilemapSourceKind::Texture) return;
    const std::string tileset = tilesetPathForTexture(request.source);
    if (imageWidth > 0) {
        ImGui::TextDisabled("%d x %d tiles", imageWidth / request.tileWidth, imageHeight / request.tileHeight);
    }
    if (existingWidth == 0) {
        ImGui::TextDisabled("Makes %s", tileset.c_str());
    } else if (existingWidth == request.tileWidth && existingHeight == request.tileHeight) {
        ImGui::TextDisabled("Uses %s", tileset.c_str());
    } else {
        ImGui::TextColored(Theme::Colors::WarningText, "Re-slices %s from %d x %d (tiles keep their ids where their place stays)", tileset.c_str(),
                           existingWidth, existingHeight);
    }
}

bool CreateTilemapDialog::showCreate() {
    if (opening) {
        ImGui::OpenPopup(createtilemap::kCreateTitle);
        opening = false;
    }
    if (!EditorModal::begin(createtilemap::kCreateTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return false;
    drawSource();
    drawTileSize();
    // S106 R94: the Tile Rules the tilemap is made from
    if (request.kind == TilemapSourceKind::TileRules) {
        if (!rulesSummary.empty()) ImGui::TextDisabled("%s", rulesSummary.c_str());
        ImGui::TextDisabled("Makes a Grid, a Values layer and a Rule layer per rule layer");
    } else {
        ImGui::SetNextItemWidth(Theme::dpi(160.0f));
        EditorModal::combo("Tile Rules", "template", &request.ruleTemplate, ruleTemplateChoices());
        ImGui::SetItemTooltip("Paint values (Solid) and let a template's rules draw the edges and corners");
        if (request.ruleTemplate > 0) {
            ImGui::SetNextItemWidth(Theme::dpi(120.0f));
            EditorModal::inputInt("Origin Tile", "origin_tile", &request.originTile);
            request.originTile = std::max(request.originTile, 0);
            ImGui::TextDisabled("The block's top-left tile. Makes a .tilerules (value Solid, which collides), a Values layer and a Rule layer");
        }
    }
    if (!error.empty()) {
        EditorModal::error(error);
        ImGui::TextColored(Theme::Colors::WarningText, "%s", error.c_str());
    }
    ImGui::Separator();
    bool created = false;
    if (EditorModal::button("Create", "ok")) {
        CreateTilemapResult result;
        std::string why;
        if (createTilemap(project, sceneId, request, result, why)) {
            created = true;
            TilemapTools::get().activate(TileTool::Paint);
            ImGui::CloseCurrentPopup();
        } else {
            error = why;
        }
    }
    ImGui::SameLine();
    if (EditorModal::button("Cancel", "cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return created;
}

void CreateTilemapDialog::showChoose() {
    if (choosingOpen) {
        ImGui::OpenPopup(createtilemap::kChooseTitle);
        choosingOpen = false;
    }
    if (!EditorModal::begin(createtilemap::kChooseTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    EditorModal::message("The project has several tilesets: choose the one the new Tilemap Layer paints with");
    ImGui::TextUnformatted("The new Tilemap Layer paints with:");
    ImGui::SetNextItemWidth(Theme::dpi(280.0f));
    EditorModal::combo("##ChooseTilesetList", "tileset", &chooseIndex, chooseList);
    ImGui::Separator();
    if (EditorModal::button("Assign", "ok")) {
        SceneProject* sceneProject = project ? project->getScene(chooseScene) : nullptr;
        if (sceneProject && sceneProject->scene && sceneProject->scene->isEntityCreated(chooseLayer) && chooseIndex >= 0 &&
            chooseIndex < (int)chooseList.size()) {
            const AssetRef tileset = project->makeAssetRef(chooseList[(size_t)chooseIndex], AssetPathBase::Assets);
            CommandHandle::get(chooseScene)->addCommandNoMerge(
                new PropertyCmd<AssetRef>(project, chooseScene, chooseLayer, ComponentType::TilemapLayerComponent, "tileset", tileset));
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (EditorModal::button("Cancel", "cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

bool CreateTilemapDialog::show() {
    const bool created = showCreate();
    showChoose();
    return created;
}

}  // namespace jasperengine::editor::tilemap
