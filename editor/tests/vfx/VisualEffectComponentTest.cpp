// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R30, AC49: a Visual Effect's override is one property per exposed name, "overrides.<name>":
// the Catalog reads it with the entry's type, and a prefab override copies that one entry by name
// (made where the target has none, removed where the source has none), the others untouched.
// VisualEffectReflect (R24, R29, R30, R106, AC14, AC49): every saved field, keyed overrides and
// both kinds of path binding included, saves and loads through the scene codec to the same text;
// a clone keeps them, its Spline binding following the copied Spline; keyed overrides are prefab
// overrides one parameter at a time, applied as an instance loads.

#include "Catalog.h"
#include "Scene.h"
#include "Stream.h"
#include "component/Transform.h"
#include "component/VisualEffectComponent.h"
#include "project/ProjectPrefabInternal.h"
#include "registry/EntityCloner.h"

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

namespace VisualEffectComponentTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

Entity addEffect(Scene& scene) {
    const Entity entity = scene.createEntity();
    scene.addComponent<Transform>(entity, Transform());
    VisualEffectComponent component;
    component.effect = "Effects/slash.vfx";
    scene.addComponent<VisualEffectComponent>(entity, component);
    return entity;
}

TEST(VisualEffectComponent, OverridesAreOnePropertyPerName) {
    Scene scene;
    const Entity a = addEffect(scene);
    const Entity b = addEffect(scene);
    VisualEffectOverride power;
    power.name = "power";
    power.type = "float";
    power.value = 1.5f;
    VisualEffectOverride tint;
    tint.name = "tint";
    tint.type = "color";
    tint.color = Vector4(1.0f, 0.5f, 0.0f, 1.0f);
    scene.getComponent<VisualEffectComponent>(a).overrides = {power, tint};

    const PropertyData property = Catalog::findProperty(&scene, a, ComponentType::VisualEffectComponent, "overrides.power");
    ASSERT_TRUE(property.ref);
    EXPECT_EQ(property.type, PropertyType::Float);
    EXPECT_FLOAT_EQ(*static_cast<float*>(property.ref), 1.5f);
    const PropertyData color = Catalog::findProperty(&scene, a, ComponentType::VisualEffectComponent, "overrides.tint");
    ASSERT_TRUE(color.ref);
    EXPECT_EQ(color.type, PropertyType::Vector4);
    EXPECT_TRUE(Catalog::findEntityProperties(&scene, a, ComponentType::VisualEffectComponent).count("overrides.tint"));

    // b overrides tint itself; a prefab override of power alone leaves it
    VisualEffectOverride ownTint = tint;
    ownTint.color = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    scene.getComponent<VisualEffectComponent>(b).overrides = {ownTint};
    Catalog::copyPropertyValue(&scene, a, &scene, b, ComponentType::VisualEffectComponent, "overrides.power");
    const VisualEffectComponent& target = scene.getComponent<VisualEffectComponent>(b);
    ASSERT_EQ(target.overrides.size(), 2u);
    EXPECT_EQ(target.overrides[0], ownTint);
    EXPECT_EQ(target.overrides[1], power);

    scene.getComponent<VisualEffectComponent>(a).overrides.clear();
    Catalog::copyPropertyValue(&scene, a, &scene, b, ComponentType::VisualEffectComponent, "overrides.power");
    ASSERT_EQ(scene.getComponent<VisualEffectComponent>(b).overrides.size(), 1u) << "removed where the source has none";
    EXPECT_EQ(scene.getComponent<VisualEffectComponent>(b).overrides[0], ownTint);
}

// every saved field away from its default (`spline`: the Spline binding's GameObject)
VisualEffectComponent authoredEffect(Entity spline) {
    VisualEffectComponent component;
    component.enabled = false;
    component.effect = AssetRef("Effects/blast.vfx", Guid::parse("0123456789abcdef0123456789abcdef"));
    component.playOnAwake = false;
    component.loop = VisualEffectLoop::On;
    component.speed = 1.5f;
    component.time = 0.25f;
    component.driveTime = true;
    component.useUnscaledTime = true;
    component.seed = 42;
    component.autoRandomSeed = false;
    component.stopAction = VisualEffectStopAction::Destroy;
    component.screenEffects = false;
    component.renderMode = VisualEffectRenderMode::Auto;
    VisualEffectPathBinding ends;
    ends.path = "flight";
    ends.mode = VisualEffectPathMode::Endpoints;
    ends.from = Vector3(1.0f, 2.0f, 3.0f);
    ends.to = Vector3(4.0f, 5.0f, 6.0f);
    VisualEffectPathBinding follow;
    follow.path = "swing";
    follow.mode = VisualEffectPathMode::Spline;
    follow.spline = spline;
    component.paths = {ends, follow};
    VisualEffectOverride power;
    power.name = "power";
    power.type = "float";
    power.value = 2.5f;
    VisualEffectOverride tint;
    tint.name = "tint";
    tint.type = "color";
    tint.color = Vector4(1.0f, 0.5f, 0.0f, 1.0f);
    VisualEffectOverride palette;
    palette.name = "palette";
    palette.type = "gradient";
    palette.gradient.colorKeys = {GradientColorKey{0.0f, Vector3(1.0f, 0.0f, 0.0f)}, GradientColorKey{1.0f, Vector3(0.0f, 0.25f, 1.0f)}};
    component.overrides = {power, tint, palette};
    return component;
}

// the saved fields (not needUpdate nor timeKeyed, which are runtime)
void expectSameSaved(const VisualEffectComponent& actual, const VisualEffectComponent& expected) {
    EXPECT_EQ(actual.enabled, expected.enabled);
    EXPECT_EQ(actual.effect, expected.effect);
    EXPECT_EQ(actual.playOnAwake, expected.playOnAwake);
    EXPECT_EQ(actual.loop, expected.loop);
    EXPECT_FLOAT_EQ(actual.speed, expected.speed);
    EXPECT_FLOAT_EQ(actual.time, expected.time);
    EXPECT_EQ(actual.driveTime, expected.driveTime);
    EXPECT_EQ(actual.useUnscaledTime, expected.useUnscaledTime);
    EXPECT_EQ(actual.seed, expected.seed);
    EXPECT_EQ(actual.autoRandomSeed, expected.autoRandomSeed);
    EXPECT_EQ(actual.stopAction, expected.stopAction);
    EXPECT_EQ(actual.screenEffects, expected.screenEffects);
    EXPECT_EQ(actual.renderMode, expected.renderMode);
    EXPECT_EQ(actual.paths, expected.paths);
    EXPECT_EQ(actual.overrides, expected.overrides);
}

Entity addAuthored(Scene& scene, const VisualEffectComponent& component) {
    const Entity entity = scene.createUserEntity();
    scene.addComponent<Transform>(entity, Transform());
    scene.addComponent<VisualEffectComponent>(entity, component);
    return entity;
}

TEST(VisualEffectReflect, SavesAndLoadsEveryField) {
    Scene scene;
    const Entity spline = scene.createUserEntity();
    scene.addComponent<Transform>(spline, Transform());
    const VisualEffectComponent authored = authoredEffect(spline);
    const Entity entity = addAuthored(scene, authored);

    const YAML::Node components = Stream::encodeComponents(entity, &scene, scene.getSignature(entity));
    const YAML::Node node = components["visualeffect"];
    ASSERT_TRUE(node) << "scene YAML key";
    for (const char* key : {"enabled", "effect", "playOnAwake", "loop", "speed", "time", "driveTime", "useUnscaledTime",
                            "autoRandomSeed", "seed", "stopAction", "screenEffects", "renderMode", "paths", "overrides"}) {
        EXPECT_TRUE(node[key]) << key;
    }
    for (const char* key : {"needUpdate", "timeKeyed"}) {
        EXPECT_FALSE(node[key]) << key << " is runtime";
    }
    ASSERT_EQ(node["overrides"].size(), 3u);

    // the text a scene file holds, loaded into another scene
    const std::string text = YAML::Dump(components);
    Scene other;
    const Entity copy = other.createUserEntity();
    Stream::decodeComponents(copy, NULL_ENTITY, &other, YAML::Load(text));
    ASSERT_TRUE(other.findComponent<VisualEffectComponent>(copy));
    expectSameSaved(other.getComponent<VisualEffectComponent>(copy), authored);
    EXPECT_TRUE(other.getComponent<VisualEffectComponent>(copy).needUpdate) << "a loaded one binds again";
    EXPECT_EQ(YAML::Dump(Stream::encodeComponents(copy, &other, other.getSignature(copy))), text) << "a second trip writes the same text";

    // defaults write only what has no default
    VisualEffectComponent plain;
    plain.effect = "Effects/slash.vfx";
    const Entity plainEntity = addAuthored(scene, plain);
    const YAML::Node plainNode = Stream::encodeComponents(plainEntity, &scene, scene.getSignature(plainEntity))["visualeffect"];
    ASSERT_TRUE(plainNode);
    for (const char* key : {"playOnAwake", "loop", "speed", "time", "seed", "renderMode", "paths", "overrides"}) {
        EXPECT_FALSE(plainNode[key]) << key << " at its default is not written";
    }
}

TEST(VisualEffectReflect, ClonesEveryFieldAndItsSplineBinding) {
    Scene scene;
    const Entity root = scene.createUserEntity();
    scene.addComponent<Transform>(root, Transform());
    const Entity spline = scene.createUserEntity();
    Transform splineTransform;
    splineTransform.parent = root;
    scene.addComponent<Transform>(spline, splineTransform);
    const VisualEffectComponent authored = authoredEffect(spline);
    scene.addComponent<VisualEffectComponent>(root, authored);
    scene.getComponent<VisualEffectComponent>(root).needUpdate = false;
    scene.getComponent<VisualEffectComponent>(root).timeKeyed = true;

    const std::vector<Entity> copies = EntityCloner::clone(&scene, EntityCloner::collectHierarchy(&scene, root), &scene);
    ASSERT_EQ(copies.size(), 2u);
    ASSERT_TRUE(scene.findComponent<VisualEffectComponent>(copies[0]));
    const VisualEffectComponent& copy = scene.getComponent<VisualEffectComponent>(copies[0]);
    VisualEffectComponent expected = authored;
    expected.paths[1].spline = copies[1];
    expectSameSaved(copy, expected);
    EXPECT_EQ(copy.paths[1].spline, copies[1]) << "the Spline binding follows the copied Spline";
    EXPECT_TRUE(copy.needUpdate) << "the copy binds its own instance";
    EXPECT_FALSE(copy.timeKeyed);
    expectSameSaved(scene.getComponent<VisualEffectComponent>(root), authored);
}

// AC49: an instance's keyed override (overrides.<name>) is a prefab override of that parameter
// alone; applied as the instance loads, it beats the prefab's value and leaves the others following it
TEST(VisualEffectReflect, KeyedOverridesArePrefabOverrides) {
    const ComponentType type = ComponentType::VisualEffectComponent;
    VisualEffectOverride basePower;
    basePower.name = "power";
    basePower.type = "float";
    basePower.value = 1.0f;
    VisualEffectComponent base;
    base.effect = "Effects/blast.vfx";
    base.overrides = {basePower};
    Scene asset;
    const Entity assetRoot = addAuthored(asset, base);

    VisualEffectOverride power = basePower;
    power.value = 3.0f;
    VisualEffectOverride tint;
    tint.name = "tint";
    tint.type = "color";
    tint.color = Vector4(0.0f, 0.5f, 1.0f, 1.0f);
    VisualEffectComponent edited = base;
    edited.overrides = {power, tint};
    Scene instance;
    const Entity instanceRoot = addAuthored(instance, edited);
    EXPECT_EQ(prefabinternal::diffComponentProperties(&asset, assetRoot, &instance, instanceRoot, type),
              (std::vector<std::string>{"overrides.power", "overrides.tint"}));

    // the prefab instance loads from the prefab, then takes its recorded overrides
    prefabinternal::ScratchEntity values;
    values.takeComponents(&instance, instanceRoot, Catalog::componentTypeToSignature(&instance, type));
    Scene loaded;
    const Entity loadedRoot = addAuthored(loaded, base);
    std::set<std::string> names{"overrides.power"};
    prefabinternal::copyProperties(values, &loaded, loadedRoot, type, names, "test");
    const VisualEffectComponent& afterPower = loaded.getComponent<VisualEffectComponent>(loadedRoot);
    ASSERT_EQ(afterPower.overrides.size(), 1u) << "tint is not one of the instance's recorded overrides";
    EXPECT_EQ(afterPower.overrides[0], power);
    EXPECT_EQ(afterPower.effect, base.effect);

    std::set<std::string> tintName{"overrides.tint"};
    prefabinternal::copyProperties(values, &loaded, loadedRoot, type, tintName, "test");
    const VisualEffectComponent& afterTint = loaded.getComponent<VisualEffectComponent>(loadedRoot);
    ASSERT_EQ(afterTint.overrides.size(), 2u);
    EXPECT_EQ(afterTint.overrides[0], power);
    EXPECT_EQ(afterTint.overrides[1], tint);
}

}  // namespace VisualEffectComponentTest_cpp
