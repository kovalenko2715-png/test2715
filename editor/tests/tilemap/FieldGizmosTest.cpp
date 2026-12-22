// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// S106 R45, R46, R91, R92, R113, D9, AC29: the Scene view's script-field gizmos gathered from declared
// attributes and stored values, one test per hint kind (radius and area in world units and in cells of
// the nearest Grid, points, path, loop, link to one target and to a list with a destroyed one, label,
// tint), R45's error marks, nothing read with Field Gizmos off and nothing selected, the points' world
// mapping and cell snapping, and the budget of 500 visible objects (perfSlack, docs/testing.md).

#include <gtest/gtest.h>

#include "Scene.h"
#include "component/GridComponent.h"
#include "component/ScriptComponent.h"
#include "component/Transform.h"
#include "math/Matrix4.h"
#include "render/gizmo/FieldGizmos.h"
#include "support/EditorTestSupport.h"
#include "util/Color.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace FieldGizmosTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // what the test's scripts declare, by property name; `calls` counts the lookups
    struct Declared {
        std::map<std::string, ScriptPropertyAttributes> attributes;
        int calls = 0;

        FieldAttributesLookup lookup() {
            return [this](const ScriptEntry&, const ScriptProperty& property) {
                calls++;
                auto it = attributes.find(property.name);
                return it == attributes.end() ? ScriptPropertyAttributes() : it->second;
            };
        }
    };

    ScriptPropertyAttributes hint(ScriptPropertyGizmo gizmo, ScriptPropertyUnit unit = ScriptPropertyUnit::World) {
        ScriptPropertyAttributes a;
        a.gizmo = gizmo;
        a.unit = unit;
        return a;
    }

    ScriptProperty property(const std::string& name, ScriptPropertyType type, ScriptPropertyValue value,
                            ScriptPropertyType elementType = ScriptPropertyType::Float) {
        ScriptProperty p;
        p.name = name;
        p.type = type;
        p.elementType = elementType;
        p.value = std::move(value);
        p.defaultValue = p.value;
        return p;
    }

    ScriptPropertyList vectors(const std::vector<Vector2>& points) {
        ScriptPropertyList list;
        for (const Vector2& p : points) list.items.push_back(p);
        return list;
    }

    Entity object(Scene& scene, const Vector3& world, Entity parent = NULL_ENTITY) {
        const Entity entity = scene.createUserEntity();
        scene.addComponent<Transform>(entity, {});
        if (parent != NULL_ENTITY) scene.addEntityChild(parent, entity, false);
        scene.getComponent<Transform>(entity).worldPosition = world;
        return entity;
    }

    void script(Scene& scene, Entity entity, std::vector<ScriptProperty> properties, const std::string& name = "Enemy") {
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        entry.path = AssetRef("lua/" + name + ".lua");
        entry.className = name;
        entry.properties = std::move(properties);
        ScriptComponent component;
        component.scripts.push_back(std::move(entry));
        scene.addComponent<ScriptComponent>(entity, component);
    }

    Entity grid(Scene& scene, const Vector2& cellSize, TileGridPlane plane = TileGridPlane::XY) {
        const Entity entity = object(scene, Vector3(0, 0, 0));
        GridComponent component;
        component.cellSize = cellSize;
        component.plane = plane;
        scene.addComponent<GridComponent>(entity, component);
        return entity;
    }

    bool closeTo(const Vector3& a, const Vector3& b) {
        return std::fabs(a.x - b.x) < 1e-3f && std::fabs(a.y - b.y) < 1e-3f && std::fabs(a.z - b.z) < 1e-3f;
    }

    // an orthographic view: 2 pixels per world unit, y up, the origin at (400, 300)
    bool fieldGizmosTestProject(const Vector3& world, Vector2& screen) {
        screen = Vector2(400.0f + world.x * 2.0f, 300.0f - world.y * 2.0f);
        return true;
    }

}

TEST(FieldGizmos, RadiusInWorldUnitsAndInCellsOfTheNearestGrid) {
    Scene scene;
    Declared declared;
    declared.attributes["sight"] = hint(ScriptPropertyGizmo::Radius, ScriptPropertyUnit::Cells);
    declared.attributes["reach"] = hint(ScriptPropertyGizmo::Radius);
    const Entity g = grid(scene, Vector2(16, 8));
    const Entity layer = object(scene, Vector3(0, 0, 0), g);
    const Entity guard = object(scene, Vector3(10, 20, 0), layer);
    script(scene, guard, {property("sight", ScriptPropertyType::Float, 3.0f), property("reach", ScriptPropertyType::Int, 5)});
    // no Grid above: cells are world units
    const Entity loose = object(scene, Vector3(-50, 0, 0));
    script(scene, loose, {property("sight", ScriptPropertyType::Float, 2.0f)});

    FieldGizmoSet set;
    FieldGizmos::gather(&scene, {}, true, declared.lookup(), set);
    ASSERT_EQ(set.circles.size(), 3u);
    EXPECT_EQ(set.objects, 2u);
    EXPECT_FLOAT_EQ(set.circles[0].radius, 48.0f) << "3 cells of the grandparent Grid, its cell width 16";
    EXPECT_TRUE(closeTo(set.circles[0].center, Vector3(10, 20, 0)));
    EXPECT_FLOAT_EQ(set.circles[1].radius, 5.0f) << "world units";
    EXPECT_FLOAT_EQ(set.circles[2].radius, 2.0f) << "no Grid: world units";
    EXPECT_EQ(set.circles[0].source.entity, guard);
    EXPECT_EQ(set.circles[1].source.propertyIndex, 1u);

    FieldGizmoScreen screen;
    FieldGizmos::project(set, fieldGizmosTestProject, screen);
    ASSERT_EQ(screen.strokes.size(), 3u);
    EXPECT_EQ(screen.strokes[0].count, static_cast<uint32_t>(FieldGizmos::CIRCLE_SEGMENTS));
    EXPECT_TRUE(screen.strokes[0].closed);
    // the first segment point: centre + radius along u, in pixels
    EXPECT_FLOAT_EQ(screen.points[screen.strokes[0].first].x, 400.0f + (10.0f + 48.0f) * 2.0f);
}

TEST(FieldGizmos, AreaIsARectangleInTheGridsPlane) {
    Scene scene;
    Declared declared;
    declared.attributes["room"] = hint(ScriptPropertyGizmo::Area, ScriptPropertyUnit::Cells);
    const Entity g = grid(scene, Vector2(16, 8), TileGridPlane::XZ);
    const Entity door = object(scene, Vector3(4, 0, 4), g);
    script(scene, door, {property("room", ScriptPropertyType::Vector2, Vector2(2, 3))});

    FieldGizmoSet set;
    FieldGizmos::gather(&scene, {door}, false, declared.lookup(), set);
    ASSERT_EQ(set.rects.size(), 1u);
    EXPECT_FLOAT_EQ(set.rects[0].size.x, 32.0f);
    EXPECT_FLOAT_EQ(set.rects[0].size.y, 24.0f);
    EXPECT_TRUE(closeTo(set.rects[0].plane.v, Vector3(0, 0, -1))) << "an XZ Grid's v runs along -z";

    FieldGizmoScreen screen;
    FieldGizmos::project(set, fieldGizmosTestProject, screen);
    ASSERT_EQ(screen.strokes.size(), 1u);
    EXPECT_EQ(screen.strokes[0].count, 4u);
    EXPECT_TRUE(screen.strokes[0].closed);
}

TEST(FieldGizmos, PointsPathAndLoopAreLocalToTheirObject) {
    Scene scene;
    Declared declared;
    declared.attributes["spots"] = hint(ScriptPropertyGizmo::Points);
    declared.attributes["patrol"] = hint(ScriptPropertyGizmo::Path);
    declared.attributes["ring"] = hint(ScriptPropertyGizmo::Loop);
    declared.attributes["hover"] = hint(ScriptPropertyGizmo::Path);
    const Entity walker = object(scene, Vector3(100, 50, 0));
    ScriptPropertyList hover;
    hover.items.push_back(Vector3(0, 0, 2));
    hover.items.push_back(Vector3(1, 2, 3));
    script(scene, walker, {property("spots", ScriptPropertyType::List, vectors({{1, 1}, {2, 2}}), ScriptPropertyType::Vector2),
                           property("patrol", ScriptPropertyType::List, vectors({{0, 0}, {16, 0}, {16, 16}}), ScriptPropertyType::Vector2),
                           property("ring", ScriptPropertyType::List, vectors({{0, 0}, {8, 0}, {8, 8}}), ScriptPropertyType::Vector2),
                           property("hover", ScriptPropertyType::List, hover, ScriptPropertyType::Vector3)});

    FieldGizmoSet set;
    FieldGizmos::gather(&scene, {walker}, false, declared.lookup(), set);
    ASSERT_EQ(set.polylines.size(), 4u);
    const FieldGizmoPolyline& patrol = set.polylines[1];
    EXPECT_EQ(patrol.kind, ScriptPropertyGizmo::Path);
    ASSERT_EQ(patrol.count, 3u);
    EXPECT_TRUE(closeTo(set.points[patrol.first + 1], Vector3(116, 50, 0))) << "offsets from the GameObject (R46)";
    EXPECT_TRUE(closeTo(set.points[patrol.first + 2], Vector3(116, 66, 0)));
    EXPECT_TRUE(set.polylines[3].vec3);
    EXPECT_TRUE(closeTo(set.points[set.polylines[3].first + 1], Vector3(101, 52, 3)));

    // moving the object moves its points
    scene.getComponent<Transform>(walker).worldPosition = Vector3(0, 0, 0);
    FieldGizmos::gather(&scene, {walker}, false, declared.lookup(), set);
    EXPECT_TRUE(closeTo(set.points[set.polylines[1].first + 1], Vector3(16, 0, 0)));

    FieldGizmoScreen screen;
    FieldGizmos::project(set, fieldGizmosTestProject, screen);
    // points: dots only; path: an open stroke; loop: a closed one; hover: an open one
    ASSERT_EQ(screen.strokes.size(), 3u);
    EXPECT_FALSE(screen.strokes[0].closed);
    EXPECT_EQ(screen.strokes[0].count, 3u);
    EXPECT_TRUE(screen.strokes[1].closed);
    EXPECT_EQ(screen.dots.size(), 2u + 3u + 3u + 2u) << "every point is a dot";
}

TEST(FieldGizmos, LinkDrawsAnArrowToEachTargetThatExists) {
    Scene scene;
    Declared declared;
    declared.attributes["door"] = hint(ScriptPropertyGizmo::Link);
    declared.attributes["waypoints"] = hint(ScriptPropertyGizmo::Link);
    const Entity a = object(scene, Vector3(10, 0, 0));
    const Entity b = object(scene, Vector3(20, 0, 0));
    const Entity doomed = object(scene, Vector3(30, 0, 0));
    const Entity guard = object(scene, Vector3(0, 0, 0));
    ScriptPropertyList waypoints;
    waypoints.items.push_back(EntityReference{a, 0});
    waypoints.items.push_back(EntityReference{doomed, 0});
    waypoints.items.push_back(EntityReference{NULL_ENTITY, 0});
    waypoints.items.push_back(EntityReference{b, 0});
    waypoints.items.push_back(EntityReference{a, 7});   // another scene's GameObject: not this view's
    script(scene, guard, {property("door", ScriptPropertyType::EntityReference, EntityReference{b, 0}),
                          property("waypoints", ScriptPropertyType::List, waypoints, ScriptPropertyType::EntityReference)});
    scene.destroyEntity(doomed);

    FieldGizmoSet set;
    FieldGizmos::gather(&scene, {guard}, false, declared.lookup(), set);
    ASSERT_EQ(set.arrows.size(), 3u) << "the door, then waypoints 0 and 3: the destroyed, unset and other-scene ones draw none";
    EXPECT_EQ(set.arrows[0].target, b);
    EXPECT_EQ(set.arrows[0].element, -1);
    EXPECT_EQ(set.arrows[1].target, a);
    EXPECT_EQ(set.arrows[1].element, 0);
    EXPECT_EQ(set.arrows[2].target, b);
    EXPECT_EQ(set.arrows[2].element, 3);
    EXPECT_TRUE(closeTo(set.arrows[2].from, Vector3(0, 0, 0)));
    EXPECT_TRUE(closeTo(set.arrows[2].to, Vector3(20, 0, 0)));
    EXPECT_TRUE(set.errors.empty()) << "a destroyed target is check_level's finding, not R45's";
}

TEST(FieldGizmos, LabelsStackAndTintColoursTheObject) {
    Scene scene;
    Declared declared;
    declared.attributes["hp"] = hint(ScriptPropertyGizmo::Label);
    declared.attributes["kind"] = hint(ScriptPropertyGizmo::Label);
    declared.attributes["colour"] = hint(ScriptPropertyGizmo::Tint);
    declared.attributes["sight"] = hint(ScriptPropertyGizmo::Radius);
    declared.attributes["kind"].enumOptions = {ScriptEnumOption{"Grunt"}, ScriptEnumOption{"Archer"}};
    const Entity archer = object(scene, Vector3(5, 5, 0));
    script(scene, archer, {property("hp", ScriptPropertyType::Int, 7), property("kind", ScriptPropertyType::Enum, std::string("Archer")),
                           property("sight", ScriptPropertyType::Float, 4.0f),
                           property("colour", ScriptPropertyType::Color4, Vector4(1.0f, 0.5f, 0.0f, 1.0f))});

    FieldGizmoSet set;
    FieldGizmos::gather(&scene, {archer}, false, declared.lookup(), set);
    ASSERT_EQ(set.labels.size(), 2u);
    EXPECT_EQ(set.labels[0].text, "7");
    EXPECT_EQ(set.labels[0].line, 0);
    EXPECT_EQ(set.labels[1].text, "Archer");
    EXPECT_EQ(set.labels[1].line, 1);
    ASSERT_EQ(set.frames.size(), 1u);
    EXPECT_EQ(set.frames[0].entity, archer);
    ASSERT_EQ(set.circles.size(), 1u);
    EXPECT_FLOAT_EQ(set.circles[0].color.x, 1.0f) << "the object's gizmos take its tint";
    EXPECT_NEAR(set.circles[0].color.y, Color::linearTosRGB(Vector3(1.0f, 0.5f, 0.0f)).y, 1e-4f) << "shown as the Inspector's swatch";
    EXPECT_FLOAT_EQ(set.labels[0].color.z, 0.0f);
    EXPECT_TRUE(set.errors.empty());

    FieldGizmoScreen screen;
    FieldGizmos::project(set, fieldGizmosTestProject, screen);
    EXPECT_EQ(screen.texts.size(), 2u);
}

TEST(FieldGizmos, ErrorMarksForEveryR45IssueWhateverTheHint) {
    Scene scene;
    Declared declared;
    ScriptPropertyAttributes required;
    required.required = true;
    declared.attributes["door"] = required;
    ScriptPropertyAttributes kind;
    kind.enumOptions = {ScriptEnumOption{"Grunt"}, ScriptEnumOption{"Archer"}};
    declared.attributes["kind"] = kind;
    ScriptPropertyAttributes speed;
    speed.hasMin = speed.hasMax = true;
    speed.min = 0.0;
    speed.max = 10.0;
    speed.gizmo = ScriptPropertyGizmo::Label;
    declared.attributes["speed"] = speed;
    const Entity broken = object(scene, Vector3(1, 2, 0));
    script(scene, broken, {property("door", ScriptPropertyType::EntityReference, EntityReference{}),
                           property("kind", ScriptPropertyType::Enum, std::string("Wizard")),
                           property("speed", ScriptPropertyType::Float, 12.0f)});
    const Entity fine = object(scene, Vector3(0, 0, 0));
    script(scene, fine, {property("kind", ScriptPropertyType::Enum, std::string("Grunt"))});

    FieldGizmoSet set;
    FieldGizmos::gather(&scene, {}, true, declared.lookup(), set);
    ASSERT_EQ(set.errors.size(), 1u) << "one mark per object with issues";
    EXPECT_EQ(set.errors[0].entity, broken);
    ASSERT_EQ(set.errors[0].issues.size(), 3u);
    EXPECT_EQ(set.errors[0].issues[0].kind, ScriptPropertyIssueKind::RequiredUnset);
    EXPECT_EQ(set.errors[0].issues[1].kind, ScriptPropertyIssueKind::InvalidEnum);
    EXPECT_EQ(set.errors[0].issues[2].kind, ScriptPropertyIssueKind::OutOfRange);
    EXPECT_EQ(set.labels.size(), 1u) << "the out-of-range value still draws its label";

    FieldGizmoScreen screen;
    FieldGizmos::project(set, fieldGizmosTestProject, screen);
    ASSERT_EQ(screen.marks.size(), 1u);
    EXPECT_FLOAT_EQ(screen.marks[0].at.x, 402.0f);
}

TEST(FieldGizmos, NothingIsReadWithTheToggleOffAndNothingSelected) {
    Scene scene;
    Declared declared;
    declared.attributes["sight"] = hint(ScriptPropertyGizmo::Radius);
    const Entity a = object(scene, Vector3(0, 0, 0));
    script(scene, a, {property("sight", ScriptPropertyType::Float, 3.0f)});
    const Entity b = object(scene, Vector3(9, 0, 0));
    script(scene, b, {property("sight", ScriptPropertyType::Float, 3.0f)});

    FieldGizmoSet set;
    FieldGizmos::gather(&scene, {}, false, declared.lookup(), set);
    EXPECT_TRUE(set.empty());
    EXPECT_EQ(set.objects, 0u);
    EXPECT_EQ(declared.calls, 0) << "R91: no script's attributes were looked up";

    FieldGizmos::gather(&scene, {b}, false, declared.lookup(), set);
    ASSERT_EQ(set.circles.size(), 1u) << "the selected object only";
    EXPECT_EQ(set.circles[0].source.entity, b);
    EXPECT_EQ(set.objects, 1u);

    FieldGizmos::gather(&scene, {}, true, declared.lookup(), set);
    EXPECT_EQ(set.circles.size(), 2u) << "Field Gizmos on: every object";
}

TEST(FieldGizmos, PointsMapToTheWorldAndSnapToCellCentres) {
    Scene scene;
    const Entity g = grid(scene, Vector2(16, 16));
    scene.getComponent<Transform>(g).modelMatrix = Matrix4::translateMatrix(Vector3(100, 0, 0));
    const GridComponent& component = scene.getComponent<GridComponent>(g);
    const FieldGizmoPlane plane = FieldGizmos::planeOf(&component);
    const Vector3 origin(120, 40, 0);

    const Vector3 world = FieldGizmos::pointToWorld(origin, plane, Vector2(5, -3));
    EXPECT_TRUE(closeTo(world, Vector3(125, 37, 0)));
    const ScriptPropertyElement back = FieldGizmos::worldToPoint(origin, plane, false, world);
    ASSERT_TRUE(std::holds_alternative<Vector2>(back));
    EXPECT_FLOAT_EQ(std::get<Vector2>(back).x, 5.0f);
    EXPECT_FLOAT_EQ(std::get<Vector2>(back).y, -3.0f);

    // the Grid starts at x = 100: (125, 37) is in cell (1, 2), whose centre is (124, 40)
    const Vector3 snapped = FieldGizmos::snapToCellCenter(&scene, g, component, Vector3(125, 37, 6));
    EXPECT_TRUE(closeTo(snapped, Vector3(124, 40, 6))) << snapped.x << ", " << snapped.y << ", " << snapped.z;

    EXPECT_TRUE(closeTo(FieldGizmos::planeOf(nullptr).v, Vector3(0, 1, 0))) << "no Grid: the XY plane";
}

TEST(FieldGizmos, FiveHundredVisibleObjectsCostUnderHalfAMillisecond) {
    Scene scene;
    Declared declared;
    declared.attributes["sight"] = hint(ScriptPropertyGizmo::Radius, ScriptPropertyUnit::Cells);
    declared.attributes["patrol"] = hint(ScriptPropertyGizmo::Path);
    declared.attributes["door"] = hint(ScriptPropertyGizmo::Link);
    declared.attributes["hp"] = hint(ScriptPropertyGizmo::Label);
    declared.attributes["kind"].enumOptions = {ScriptEnumOption{"Grunt"}, ScriptEnumOption{"Archer"}};
    const Entity g = grid(scene, Vector2(16, 16));
    const Entity layer = object(scene, Vector3(0, 0, 0), g);
    const Entity target = object(scene, Vector3(0, 0, 0), layer);
    for (int i = 0; i < 500; i++) {
        const Entity e = object(scene, Vector3(static_cast<float>(i % 25) * 16.0f, static_cast<float>(i / 25) * 16.0f, 0), layer);
        script(scene, e, {property("sight", ScriptPropertyType::Float, 2.0f),
                          property("patrol", ScriptPropertyType::List, vectors({{0, 0}, {16, 0}, {16, 16}, {0, 16}}), ScriptPropertyType::Vector2),
                          property("door", ScriptPropertyType::EntityReference, EntityReference{target, 0}),
                          property("hp", ScriptPropertyType::Int, i),
                          property("kind", ScriptPropertyType::Enum, std::string("Grunt"))});
    }

    FieldGizmoSet set;
    FieldGizmoScreen screen;
    const FieldAttributesLookup lookup = declared.lookup();
    FieldGizmos::gather(&scene, {}, true, lookup, set);
    EXPECT_EQ(declared.calls, 5) << "D9, R92: each script property's attributes are looked up once per gather, not per object";
    ASSERT_EQ(set.objects, 500u);
    EXPECT_EQ(set.circles.size(), 500u);
    EXPECT_EQ(set.polylines.size(), 500u);
    EXPECT_EQ(set.arrows.size(), 500u);
    EXPECT_EQ(set.labels.size(), 500u);
    EXPECT_TRUE(set.errors.empty());

    // a frame of the view: the gather and the projection to pixels, the best of several runs
    using Clock = std::chrono::steady_clock;
    double best = 1e9;
    for (int run = 0; run < 20; run++) {
        const auto start = Clock::now();
        FieldGizmos::gather(&scene, {}, true, lookup, set);
        FieldGizmos::project(set, fieldGizmosTestProject, screen);
        best = std::min(best, std::chrono::duration<double, std::micro>(Clock::now() - start).count());
    }
    EXPECT_EQ(screen.strokes.size(), 1000u);
    std::printf("[ bench ] field gizmos of 500 objects: %.1f us a frame (budget 500)\n", best);
    if (const double slack = editor::test::perfSlack(); slack > 0.0) {
        EXPECT_LE(best, 500.0 * slack);
    }
}

}
