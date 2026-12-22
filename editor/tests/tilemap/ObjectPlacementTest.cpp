// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Objects on the grid (docs/specs/S106-level-design.md R48 to R52, AC13; tilemap/ObjectPlacement.h):
// the place operation puts a prefab instance under an Object Layer at a cell by the snap rule on
// rectangle, isometric and hexagon Grids; values become per-property overrides; references by name
// resolve to objects of the same operation, and an unresolved one fails the whole operation; one
// undo step; Move Existing and Prevent per Level and per scene; the chain; the prefab's placement
// block in its file (no key without one, a variant using its base's), its undo, and a rewrite the
// file's time and size do not show. Each test runs a headless project of its own. (AC13's
// Referenced By and delete-undo part is the field gizmos'.)

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "Engine.h"
#include "Project.h"
#include "Stream.h"
#include "TempDir.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/CreatePrefabCmd.h"
#include "command/type/CreatePrefabVariantAssetCmd.h"
#include "command/type/DeleteEntityCmd.h"
#include "component/GridComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/PrefabComponent.h"
#include "component/ScriptComponent.h"
#include "render/gizmo/FieldGizmos.h"
#include "level/LevelQueries.h"
#include "tilemap/LevelEdit.h"
#include "tilemap/ObjectPlacement.h"
#include "util/Prefab.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace ObjectPlacementTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;
namespace op = jasperengine::editor::objectplacement;

namespace {

    const ComponentType SCRIPT = ComponentType::ScriptComponent;

    const char* kLever =
        "return { properties = {\n"
        "  { name = 'door', type = 'entity' },\n"
        "  { name = 'speed', type = 'float', default = 1 },\n"
        "  { name = 'spot', type = 'vec2' },\n"
        "  { name = 'patrol', type = 'list', of = 'vec2' },\n"
        "} }\n";
    const char* kNode = "return { properties = { { name = 'next', type = 'entity' } } }\n";
    const char* kPlain = "return { properties = { { name = 'hp', type = 'int', default = 3 } } }\n";

    std::string readText(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    ScriptEntry luaEntry(const std::string& file) {
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        entry.enabled = true;
        entry.path = file;
        entry.className = fs::path(file).stem().string();
        return entry;
    }

    class ObjectPlacement : public ::testing::Test {
    protected:
        jasperengine::test::TempDir dir;
        fs::path root;
        std::unique_ptr<Project> project;
        uint32_t sceneId = NULL_PROJECT_SCENE;
        Entity grid = NULL_ENTITY;
        Entity layer = NULL_ENTITY;

        void SetUp() override {
            jasperengine::editor::test::ensureEngine();
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            root = dir.path() / "project";
            fs::create_directories(root / ".jasperengine");
            fs::create_directories(root / "lua");
            fs::create_directories(root / "prefabs");
            std::ofstream(root / "project.yaml") << "name: objectplacement\nluaDir: lua\n";
            std::ofstream(root / "lua" / "lever.lua", std::ios::binary) << kLever;
            std::ofstream(root / "lua" / "node.lua", std::ios::binary) << kNode;
            std::ofstream(root / "lua" / "plain.lua", std::ios::binary) << kPlain;
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(root, false));
            std::string error;
            sceneId = project->createSceneNow("Level", SceneType::SCENE_2D, {}, false, UnsavedChoice::Discard, &error);
            ASSERT_NE(project->getScene(sceneId), nullptr) << error;
            layer = leveledit::createObjectLayer(project.get(), sceneId, NULL_ENTITY, false);
            ASSERT_NE(layer, NULL_ENTITY);
            grid = levels::parentOf(scene(), layer);
            ASSERT_NE(scene()->findComponent<GridComponent>(grid), nullptr);
            setGrid(TileGridLayout::Rectangle, 16.0f, 16.0f);
        }

        void TearDown() override {
            if (project) jasperengine::editor::test::closeProject(*project);
        }

        SceneProject* sceneProject() { return project->getScene(sceneId); }
        Scene* scene() { return sceneProject()->scene; }
        CommandHistory* history() { return CommandHandle::get(sceneId); }

        void setGrid(TileGridLayout layout, float width, float height) {
            GridComponent& component = scene()->getComponent<GridComponent>(grid);
            component.layout = layout;
            component.cellSize = Vector2(width, height);
        }

        // a prefab of one GameObject with the scripts, its scene source deleted (so no instance counts)
        fs::path makePrefab(const std::string& name, const std::vector<std::string>& files, std::optional<PrefabPlacement> placement) {
            Scene* s = scene();
            auto* create = new CreateEntityCmd(project.get(), sceneId, name, EntityCreationType::GAMEOBJECT);
            EXPECT_TRUE(history()->addCommandNoMerge(create));
            const Entity entity = create->getEntity();
            if (!files.empty()) {
                std::vector<ScriptEntry> scripts;
                for (const std::string& file : files) scripts.push_back(luaEntry(file));
                project->updateScriptProperties(sceneProject(), entity, scripts);
                ScriptComponent component;
                component.scripts = scripts;
                s->addComponent<ScriptComponent>(entity, component);
            }
            const fs::path path = fs::path("prefabs") / (name + ".prefab");
            EXPECT_TRUE(history()->addCommandNoMerge(new CreatePrefabCmd(project.get(), sceneId, path, Stream::encodeEntity(entity, s, project.get(), sceneProject()))));
            EXPECT_TRUE(history()->addCommandNoMerge(new DeleteEntityCmd(project.get(), sceneId, entity)));
            if (placement) {
                std::string error;
                EXPECT_TRUE(op::setPlacement(project.get(), path, placement, "Set Placement", error)) << error;
            }
            return path;
        }

        op::PlaceItem item(const fs::path& prefab, CellCoord cell, const std::string& name = {}, nlohmann::json values = nlohmann::json::object()) {
            op::PlaceItem out;
            out.prefab = prefab;
            out.layer = layer;
            out.cell = cell;
            out.name = name;
            out.values = std::move(values);
            return out;
        }

        op::PlaceResult place(std::vector<op::PlaceItem> items, Entity chainFrom = NULL_ENTITY) {
            op::PlaceRequest request;
            request.items = std::move(items);
            request.chainFrom = chainFrom;
            return op::place(project.get(), sceneId, request);
        }

        Vector3 positionOf(Entity entity) { return levels::localPositionOf(scene(), entity); }

        ScriptProperty* prop(Entity entity, const std::string& name) {
            ScriptComponent* component = scene()->findComponent<ScriptComponent>(entity);
            if (!component) return nullptr;
            for (ScriptEntry& entry : component->scripts) {
                for (ScriptProperty& property : entry.properties) {
                    if (property.name == name) return &property;
                }
            }
            return nullptr;
        }

        size_t childrenOf(Entity parent) {
            size_t count = 0;
            for (Entity entity : sceneProject()->entities) {
                if (levels::hasTransform(scene(), entity) && levels::parentOf(scene(), entity) == parent) count++;
            }
            return count;
        }
    };

    void expectAt(const Vector3& position, double x, double y, const std::string& what) {
        EXPECT_NEAR(position.x, x, 1e-3) << what;
        EXPECT_NEAR(position.y, y, 1e-3) << what;
    }

}

// R48, R49: each snap mode on a rectangle, an isometric and a hexagon Grid; the object reads back in
// its own cell whatever the snap; the prefab's block snap overrides the layer's
TEST_F(ObjectPlacement, EachSnapModeOnRectangleIsometricAndHexagonGrids) {
    struct Layout {
        TileGridLayout layout;
        float width, height;
    };
    const Layout layouts[] = {{TileGridLayout::Rectangle, 16.0f, 16.0f}, {TileGridLayout::Isometric, 32.0f, 16.0f}, {TileGridLayout::Hexagon, 16.0f, 16.0f}};
    PrefabPlacement block;
    const fs::path center = makePrefab("Center", {}, block);
    block.snap = ObjectSnap::CellBottom;
    const fs::path bottom = makePrefab("Bottom", {}, block);
    block.snap = ObjectSnap::CellCorner;
    const fs::path corner = makePrefab("Corner", {}, block);
    block.snap = ObjectSnap::None;
    const fs::path free = makePrefab("Free", {}, block);

    for (const Layout& layout : layouts) {
        setGrid(layout.layout, layout.width, layout.height);
        const TileGridSpec spec = gridSpecOf(scene()->getComponent<GridComponent>(grid));
        const CellCoord cell{2, 1};
        op::PlaceItem dropped = item(free, cell);
        const TilePoint inside = tilegrid::cellCenter(spec, cell);
        dropped.dropped = TilePoint{inside.x + 1.5, inside.y - 0.75};
        const op::PlaceResult placed = place({item(center, cell), item(bottom, cell), item(corner, cell), dropped});
        ASSERT_TRUE(placed.ok()) << placed.error.message;
        ASSERT_EQ(placed.placed.size(), 4u);
        TilePoint min, max;
        tilegrid::cellBounds(spec, cell, min, max);
        const TilePoint anchor = tilegrid::cellToLocal(spec, cell);
        const std::string name = std::to_string((int)layout.layout);
        expectAt(positionOf(placed.placed[0].entity), inside.x, inside.y, "Cell Center, layout " + name);
        expectAt(positionOf(placed.placed[1].entity), inside.x, min.y, "Cell Bottom, layout " + name);
        expectAt(positionOf(placed.placed[2].entity), anchor.x, anchor.y, "Cell Corner, layout " + name);
        expectAt(positionOf(placed.placed[3].entity), inside.x + 1.5, inside.y - 0.75, "None keeps the dropped point, layout " + name);
        for (const op::PlacedObject& object : placed.placed) {
            EXPECT_EQ(op::cellOfPosition(spec, positionOf(object.entity)), cell) << "the object reads back in its cell, layout " << name;
            EXPECT_EQ(levels::parentOf(scene(), object.entity), layer) << "under the Object Layer";
        }
        EXPECT_EQ(op::objectsAt(sceneProject(), layer, cell).size(), 4u);
        history()->undo();
        EXPECT_EQ(childrenOf(layer), 0u) << "one undo takes the four back";
    }
    // the hand-worked values the maths must give: rectangle 16 x 16, cell (2, 1)
    setGrid(TileGridLayout::Rectangle, 16.0f, 16.0f);
    const op::PlaceResult rect = place({item(center, {2, 1}), item(bottom, {2, 1}), item(corner, {2, 1})});
    ASSERT_TRUE(rect.ok());
    expectAt(positionOf(rect.placed[0].entity), 40.0, 24.0, "rectangle centre");
    expectAt(positionOf(rect.placed[1].entity), 40.0, 16.0, "rectangle bottom middle");
    expectAt(positionOf(rect.placed[2].entity), 32.0, 16.0, "rectangle corner");
    history()->undo();
    // isometric 32 x 16, cell (2, 1): the diamond's bottom vertex at ((2-1)*16, (2+1)*8)
    setGrid(TileGridLayout::Isometric, 32.0f, 16.0f);
    const op::PlaceResult iso = place({item(center, {2, 1}), item(bottom, {2, 1}), item(corner, {2, 1})});
    ASSERT_TRUE(iso.ok());
    expectAt(positionOf(iso.placed[0].entity), 16.0, 32.0, "diamond centre");
    expectAt(positionOf(iso.placed[1].entity), 16.0, 24.0, "diamond bottom vertex");
    expectAt(positionOf(iso.placed[2].entity), 16.0, 24.0, "diamond anchor");
    history()->undo();

    // the layer's snap when the block has none
    setGrid(TileGridLayout::Rectangle, 16.0f, 16.0f);
    scene()->getComponent<ObjectLayerComponent>(layer).snap = ObjectSnap::CellBottom;
    const op::PlaceResult layerSnap = place({item(center, {0, 0})});
    ASSERT_TRUE(layerSnap.ok());
    expectAt(positionOf(layerSnap.placed[0].entity), 8.0, 0.0, "a block without snap takes the layer's");
}

// R47, R50, R120: values are per-property overrides; a reference names an object of the same
// operation; cell values are positions relative to the object; the whole operation is one step
TEST_F(ObjectPlacement, ValuesAreOverridesAndReferencesByNameResolveInOneStep) {
    const fs::path lever = makePrefab("Lever", {"lever.lua"}, PrefabPlacement{});
    const fs::path door = makePrefab("Door", {"plain.lua"}, PrefabPlacement{});
    const size_t before = history()->position();
    const op::PlaceResult placed = place({
        item(lever, {1, 1}, "Lever B", {{"door", "Door A"}, {"speed", 5}, {"spot", {{"cell", {4, 2}}}}, {"patrol", {{"cells", {{1, 0}, {2, 0}}}}}}),
        item(door, {6, 1}, "Door A"),
    });
    ASSERT_TRUE(placed.ok()) << placed.error.kind << ": " << placed.error.message;
    EXPECT_EQ(history()->position(), before + 1) << "one undo step";
    const Entity leverEntity = placed.placed[0].entity;
    const Entity doorEntity = placed.placed[1].entity;
    EXPECT_EQ(scene()->getEntityName(leverEntity), "Lever B");
    EXPECT_EQ(scene()->getEntityName(doorEntity), "Door A");
    ASSERT_NE(prop(leverEntity, "door"), nullptr);
    EXPECT_EQ(prop(leverEntity, "door")->valueRef<EntityReference>().entity, doorEntity) << "the reference by name, to an object placed after it";
    EXPECT_FLOAT_EQ(prop(leverEntity, "speed")->valueRef<float>(), 5.0f);
    // the lever stands at (24, 24): cell (4, 2)'s centre (72, 40) is (48, 16) from it
    const Vector2 spot = prop(leverEntity, "spot")->valueRef<Vector2>();
    EXPECT_NEAR(spot.x, 48.0f, 1e-3f);
    EXPECT_NEAR(spot.y, 16.0f, 1e-3f);
    const ScriptPropertyList& patrol = prop(leverEntity, "patrol")->valueRef<ScriptPropertyList>();
    ASSERT_EQ(patrol.items.size(), 2u);
    EXPECT_EQ(std::get<Vector2>(patrol.items[0]), Vector2(0.0f, -16.0f));
    EXPECT_EQ(std::get<Vector2>(patrol.items[1]), Vector2(16.0f, -16.0f));
    EXPECT_EQ(project->getOverriddenProperties(sceneId, leverEntity, SCRIPT),
              (std::set<std::string>{"scripts[lever].door", "scripts[lever].speed", "scripts[lever].spot", "scripts[lever].patrol"}))
        << "each value is an override of its own property (R47)";
    std::set<std::string> differing;
    for (const op::ObjectValue& value : op::differingValues(project.get(), sceneProject(), leverEntity)) differing.insert(value.property);
    EXPECT_EQ(differing, (std::set<std::string>{"door", "speed", "spot", "patrol"})) << "the read-back lists what differs from the prefab";
    EXPECT_TRUE(op::differingValues(project.get(), sceneProject(), doorEntity).empty());

    history()->undo();
    EXPECT_EQ(childrenOf(layer), 0u) << "one undo takes both objects and their values";
    history()->redo();
    EXPECT_EQ(childrenOf(layer), 2u);

    // a reference to an existing GameObject by its path
    const op::PlaceResult again = place({item(lever, {3, 3}, {}, {{"door", scene()->getEntityName(grid) + "/" + scene()->getEntityName(layer) + "/Door A"}})});
    ASSERT_TRUE(again.ok()) << again.error.message;
    EXPECT_EQ(prop(again.placed[0].entity, "door")->valueRef<EntityReference>().entity, doorEntity);
}

// R46, R120: a `cells` value written by place is what the path gizmo draws on those cells, on a
// Grid away from the origin (offsets from the object's world position, FieldGizmos' convention)
TEST_F(ObjectPlacement, CellsValuesAreDrawnByThePathGizmoOnTheirCells) {
    const fs::path lever = makePrefab("Lever", {"lever.lua"}, PrefabPlacement{});
    levels::setLocalPosition(scene(), grid, Vector3(100.0f, 50.0f, 0.0f));
    levels::updateWorldValues(scene());
    const op::PlaceResult placed = place({item(lever, {1, 1}, {}, {{"patrol", {{"cells", {{3, 1}, {3, 4}}}}}, {"spot", {{"cell", {0, 2}}}}})});
    ASSERT_TRUE(placed.ok()) << placed.error.message;
    levels::updateWorldValues(scene());
    const auto lookup = [](const ScriptEntry&, const ScriptProperty& property) {
        ScriptPropertyAttributes attributes;
        if (property.name == "patrol") attributes.gizmo = ScriptPropertyGizmo::Path;
        return attributes;
    };
    FieldGizmoSet set;
    FieldGizmos::gather(scene(), {placed.placed[0].entity}, false, lookup, set);
    ASSERT_EQ(set.polylines.size(), 1u);
    ASSERT_EQ(set.polylines[0].count, 2u);
    // the cells' centres in world space: the Grid's (100, 50) plus (3*16+8, 1*16+8) and (56, 72)
    const Vector3 first = set.points[set.polylines[0].first];
    const Vector3 second = set.points[set.polylines[0].first + 1];
    EXPECT_NEAR(first.x, 156.0f, 1e-3f);
    EXPECT_NEAR(first.y, 74.0f, 1e-3f);
    EXPECT_NEAR(second.x, 156.0f, 1e-3f);
    EXPECT_NEAR(second.y, 122.0f, 1e-3f);
    // a single cell value lands on its cell too
    const Vector3 origin = levels::worldPositionOf(scene(), placed.placed[0].entity);
    const ScriptPropertyElement spot = scriptPropertyElementOf(prop(placed.placed[0].entity, "spot")->value);
    const Vector3 spotWorld = FieldGizmos::pointToWorld(origin, FieldGizmos::planeOf(&scene()->getComponent<GridComponent>(grid)), spot);
    EXPECT_NEAR(spotWorld.x, 108.0f, 1e-3f);
    EXPECT_NEAR(spotWorld.y, 90.0f, 1e-3f);
}

// R50, R124: an unresolved reference, an unknown prefab or property, a GameObject that is no Object
// Layer each fail the whole operation and leave nothing behind
TEST_F(ObjectPlacement, AFailingItemFailsTheWholeOperation) {
    const fs::path lever = makePrefab("Lever", {"lever.lua"}, PrefabPlacement{});
    const fs::path door = makePrefab("Door", {"plain.lua"}, PrefabPlacement{});
    const size_t before = history()->position();
    const size_t entities = sceneProject()->entities.size();
    const auto expectNothing = [&](const op::PlaceResult& result, const std::string& kind) {
        EXPECT_EQ(result.error.kind, kind) << result.error.message;
        EXPECT_FALSE(result.error.fix.empty()) << kind << " names its fix";
        EXPECT_EQ(history()->position(), before) << kind << ": no step";
        EXPECT_EQ(sceneProject()->entities.size(), entities) << kind << ": nothing placed";
    };
    expectNothing(place({item(door, {0, 0}, "Door A"), item(lever, {1, 0}, {}, {{"door", "Door Z"}})}), "unresolved_reference");
    EXPECT_EQ(place({item(door, {0, 0}, "Door A"), item(lever, {1, 0}, {}, {{"door", "Door Z"}})}).error.field, "items[1].values.door");
    expectNothing(place({item(door, {0, 0}), item("prefabs/Missing.prefab", {1, 0})}), "unknown_prefab");
    expectNothing(place({item(lever, {1, 0}, {}, {{"colour", 3}})}), "unknown_property");
    op::PlaceItem onGrid = item(door, {0, 0});
    onGrid.layer = grid;
    expectNothing(place({onGrid}), "not_object_layer");
    expectNothing(place({item(door, {0, 0}, "Twin"), item(door, {1, 0}, "Twin")}), "invalid_value");
    // a value of the wrong type is found once instantiated: the instances go too
    expectNothing(place({item(door, {0, 0}), item(lever, {1, 0}, {}, {{"speed", "fast"}})}), "invalid_value");
}

// R51: Move Existing moves the instance there is, Prevent refuses; counted per Level, per scene
// without one
TEST_F(ObjectPlacement, LimitsMoveExistingOrPreventPerLevel) {
    PrefabPlacement one;
    one.maxPerLevel = 1;
    const fs::path player = makePrefab("Player", {}, one);
    one.limit = PlacementLimit::Prevent;
    const fs::path boss = makePrefab("Boss", {}, one);

    const op::PlaceResult first = place({item(player, {1, 1})});
    ASSERT_TRUE(first.ok());
    const Entity hero = first.placed[0].entity;
    const op::PlaceResult second = place({item(player, {5, 4})});
    ASSERT_TRUE(second.ok()) << second.error.message;
    EXPECT_TRUE(second.placed[0].moved);
    EXPECT_EQ(second.placed[0].entity, hero) << "Move Existing moved the one there was";
    EXPECT_EQ(op::limitScope(project.get(), sceneProject(), layer, player).size(), 1u);
    expectAt(positionOf(hero), 5 * 16 + 8, 4 * 16 + 8, "to the new cell");
    history()->undo();
    expectAt(positionOf(hero), 24, 24, "undo puts it back");

    ASSERT_TRUE(place({item(boss, {2, 2})}).ok());
    const size_t before = history()->position();
    const op::PlaceResult refused = place({item(boss, {3, 3})});
    EXPECT_EQ(refused.error.kind, "limit_reached");
    EXPECT_EQ(history()->position(), before);
    EXPECT_EQ(op::limitScope(project.get(), sceneProject(), layer, boss).size(), 1u);
    EXPECT_EQ(place({item(boss, {3, 3}), item(boss, {4, 4})}).error.kind, "limit_reached") << "two in one call count too";

    // a Level each: the limit is per Level
    leveledit::NewLevel spec;
    const leveledit::LevelPlan levelA = leveledit::createLevel(project.get(), sceneId, NULL_ENTITY, spec);
    spec.at = Vector2(400.0f, 0.0f);
    const leveledit::LevelPlan levelB = leveledit::createLevel(project.get(), sceneId, NULL_ENTITY, spec);
    ASSERT_TRUE(levelA.error.empty() && levelB.error.empty());
    const Entity layerA = leveledit::createObjectLayer(project.get(), sceneId, levelA.entity, false);
    const Entity layerB = leveledit::createObjectLayer(project.get(), sceneId, levelB.entity, false);
    op::PlaceItem inA = item(boss, {0, 0});
    inA.layer = layerA;
    op::PlaceItem inB = item(boss, {0, 0});
    inB.layer = layerB;
    EXPECT_TRUE(place({inA}).ok()) << "a Level of its own: the scene's Boss does not count";
    EXPECT_TRUE(place({inB}).ok()) << "another Level, another count";
    EXPECT_EQ(place({inA}).error.kind, "limit_reached") << "but a second in Level A is refused";
    op::PlaceItem playerA = item(player, {0, 1});
    playerA.layer = layerA;
    const op::PlaceResult inLevel = place({playerA});
    ASSERT_TRUE(inLevel.ok());
    EXPECT_FALSE(inLevel.placed[0].moved) << "the scene's Player is outside Level A";
}

// R52: each new instance of a chained prefab is set on the chain property of the one before, in the
// operation and from the session's last one
TEST_F(ObjectPlacement, ChainLinksEachInstanceToTheOneBefore) {
    PrefabPlacement chained;
    chained.chain = "next";
    const fs::path node = makePrefab("Node", {"node.lua"}, chained);
    const op::PlaceResult placed = place({item(node, {0, 0}), item(node, {1, 0}), item(node, {2, 0})});
    ASSERT_TRUE(placed.ok()) << placed.error.message;
    const Entity n1 = placed.placed[0].entity, n2 = placed.placed[1].entity, n3 = placed.placed[2].entity;
    EXPECT_EQ(prop(n1, "next")->valueRef<EntityReference>().entity, n2);
    EXPECT_EQ(prop(n2, "next")->valueRef<EntityReference>().entity, n3);
    EXPECT_EQ(prop(n3, "next")->valueRef<EntityReference>().entity, NULL_ENTITY) << "the last links nothing yet";
    const op::PlaceResult more = place({item(node, {3, 0})}, n3);
    ASSERT_TRUE(more.ok());
    EXPECT_EQ(prop(n3, "next")->valueRef<EntityReference>().entity, more.placed[0].entity) << "the session's last one takes the new one";
    EXPECT_EQ(project->getOverriddenProperties(sceneId, n3, SCRIPT), (std::set<std::string>{"scripts[node].next"}));
    // an explicit value wins over the chain
    const op::PlaceResult given = place({item(node, {0, 5}, {}, {{"next", scene()->getEntityName(grid) + "/" + scene()->getEntityName(layer) + "/" + scene()->getEntityName(n1)}}),
                                         item(node, {1, 5})});
    ASSERT_TRUE(given.ok()) << given.error.message;
    EXPECT_EQ(prop(given.placed[0].entity, "next")->valueRef<EntityReference>().entity, n1);
}

// R49: the block lives in the prefab file under `placement`, an old prefab gets no key, a variant
// uses its base's until it has its own, and setting it is one undoable step of the project history
TEST_F(ObjectPlacement, PlacementBlockInTheFileVariantsAndUndo) {
    const fs::path plain = makePrefab("Plain", {}, std::nullopt);
    EXPECT_EQ(readText(root / plain).find("placement"), std::string::npos) << "a prefab without a block writes no key";
    EXPECT_FALSE(op::placementOf(project.get(), plain));

    PrefabPlacement block;
    block.color = Vector4(0.9f, 0.3f, 0.3f, 1.0f);
    block.snap = ObjectSnap::CellBottom;
    block.maxPerLevel = 2;
    block.limit = PlacementLimit::Prevent;
    block.chain = "next";
    std::string error;
    ASSERT_TRUE(op::setPlacement(project.get(), plain, block, "Set Placement", error)) << error;
    const YAML::Node file = YAML::Load(readText(root / plain));
    ASSERT_TRUE(file["placement"]) << readText(root / plain);
    EXPECT_EQ(file["placement"]["snap"].as<std::string>(), "cellbottom");
    EXPECT_EQ(file["placement"]["maxPerLevel"].as<int>(), 2);
    EXPECT_EQ(file["placement"]["limit"].as<std::string>(), "prevent");
    EXPECT_EQ(file["placement"]["chain"].as<std::string>(), "next");
    EXPECT_EQ(file["version"].as<int>(), Prefab::FILE_VERSION) << "no version bump";
    EXPECT_EQ(op::placementOf(project.get(), plain), block);
    // a save of the prefab for another reason keeps it
    ASSERT_EQ(project->savePrefabToDisk(plain), SaveResult::Saved);
    EXPECT_EQ(prefabplacement::fromFile(YAML::Load(readText(root / plain))), block);

    const fs::path variant = "prefabs/Plain Variant.prefab";
    ASSERT_TRUE(project->getProjectCommandHistory()->addCommandNoMerge(new CreatePrefabVariantAssetCmd(project.get(), plain, variant)));
    EXPECT_FALSE(op::ownPlacementOf(project.get(), variant)) << "the variant has none of its own";
    EXPECT_EQ(op::placementOf(project.get(), variant), block) << "R49: it uses its base's";
    PrefabPlacement own = block;
    own.maxPerLevel = 0;
    ASSERT_TRUE(op::setPlacement(project.get(), variant, own, "Set Placement", error)) << error;
    EXPECT_EQ(op::placementOf(project.get(), variant), own);
    const std::vector<fs::path> listed = op::placeablePrefabs(project.get());
    EXPECT_EQ(listed, (std::vector<fs::path>{"prefabs/Plain Variant.prefab", "prefabs/Plain.prefab"})) << "the palette lists both";

    // undo on the project history puts the file back
    ASSERT_TRUE(project->getProjectCommandHistory()->undo());
    EXPECT_FALSE(op::ownPlacementOf(project.get(), variant));
    ASSERT_TRUE(project->getProjectCommandHistory()->undo());   // the variant
    ASSERT_TRUE(project->getProjectCommandHistory()->undo());   // the block
    EXPECT_FALSE(op::placementOf(project.get(), plain));
    EXPECT_EQ(readText(root / plain).find("placement"), std::string::npos);

    // R112's defaults: the same colour for the same file, one of the palette's
    EXPECT_EQ(op::defaultPlacement("prefabs/Coin.prefab"), op::defaultPlacement("other/Coin.prefab"));
    const std::vector<Vector4>& colors = op::placementColors();
    EXPECT_NE(std::find(colors.begin(), colors.end(), op::defaultPlacement("prefabs/Coin.prefab").color), colors.end());
}

// R49: a block written again within one tick of a coarse file clock (NTFS's) and at the same size
// is read again, not taken from what the file held before
TEST_F(ObjectPlacement, PlacementBlockRewrittenInTheSameTickIsReadAgain) {
    PrefabPlacement block;
    const fs::path key = makePrefab("Key", {}, block);
    ASSERT_EQ(op::placementOf(project.get(), key), block);
    const fs::file_time_type written = fs::last_write_time(root / key);
    const std::uintmax_t size = fs::file_size(root / key);
    block.maxPerLevel = 1;
    std::string error;
    ASSERT_TRUE(op::setPlacement(project.get(), key, block, "Set Placement", error)) << error;
    ASSERT_EQ(fs::file_size(root / key), size) << "maxPerLevel 0 and 1 are the same width";
    fs::last_write_time(root / key, written);
    EXPECT_EQ(op::placementOf(project.get(), key), block);
}

}
