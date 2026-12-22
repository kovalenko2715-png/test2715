// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VfxSystem (docs/specs/VFX-visual-effects.md R24-R36, AC12, AC15-AC20, AC49-AC51): what the system
// does with its instances, on a fake vfx::VfxInstance (VfxSystem::setServices), so it is tested
// without a GPU or the real instance: the step it gives each one (Speed, hit-stop, Edit mode,
// keyed Time), the transform, bindings, overrides and seeds it sends, culling, and how it routes
// markers, shakes and the end, and recycles spawns.

#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/HitStopExemptComponent.h"
#include "component/SimulationCullingComponent.h"
#include "component/SplineComponent.h"
#include "component/Transform.h"
#include "component/VisualEffectComponent.h"
#include "device/DeviceTypes.h"
#include "device/QualityResolver.h"
#include "math/AABB.h"
#include "math/Plane.h"
#include "object/VisualEffect.h"
#include "pixelart/HitStop.h"
#include "player/PlayerConfig.h"
#include "subsystem/VfxSystem.h"
#include "vfx/VfxLayerFields.h"
#include "support/AllocationCounter.h"
#include "texture/Texture.h"
#include "vfx/VfxEffectAsset.h"

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace VfxSystemTest_cpp {

using namespace jasperengine;
using VfxSys = jasperengine::VfxSystem;

constexpr double kFrame = 1.0 / 60.0;

class FakeEffect : public vfx::VfxEffectAsset {
public:
    std::string filePath;
    vfx::VfxDocument doc;
    vfx::CompiledEffect compiledEffect;
    std::vector<vfx::Issue> noIssues;
    uint32_t rev = 1;

    const std::string& path() const override { return filePath; }
    uint32_t revision() const override { return rev; }
    const vfx::VfxDocument& document() const override { return doc; }
    const vfx::CompiledEffect& compiled() const override { return compiledEffect; }
    const std::vector<vfx::Issue>& issues() const override { return noIssues; }
    bool hasCurrentBake() const override { return false; }
    void setDocument(const vfx::VfxDocument& document) override { doc = document; rev++; }
};

class FakeInstance;

// what the fakes saw: one test at a time
struct FakeWorld {
    std::map<std::string, std::shared_ptr<FakeEffect>> effects;
    std::vector<FakeInstance*> made;
    int loads = 0;
    int destroyed = 0;
    std::vector<vfx::VfxShakeStart> shakes;
    std::vector<std::pair<std::string, Vector3>> sounds;
    int warmUpRequests = 0;
};
FakeWorld world;

class FakeInstance : public vfx::VfxInstance {
public:
    std::shared_ptr<vfx::VfxEffectAsset> eff;
    int setEffectCalls = 0;
    Matrix4 transform;
    uint32_t seedValue = 0;
    std::vector<uint32_t> playedSeeds;
    double t = 0.0;
    int setTimeCalls = 0;
    int updates = 0;
    vfx::VfxUpdate last;
    vfx::LoopMode loopMode = vfx::LoopMode::Asset;
    int clearOverridesCalls = 0;
    std::map<std::string, float> floats;
    std::map<std::string, Vector4> colors;
    std::map<std::string, std::pair<Vector3, Vector3>> endpoints;
    std::map<std::string, Vector3> splineStarts;
    int clearedPaths = 0;
    // a Screen layer's shake that starts at shakeAt seconds (< 0: none)
    float shakeAt = -1.0f;
    float shakeRadius = 0.0f;
    vfx::VfxBounds box;
    std::vector<vfx::VfxMarkerEvent> markerOut;
    std::vector<vfx::VfxShakeStart> shakeOut;
    vfx::FrameState frameState;

    FakeInstance(){
        markerOut.reserve(8);
        shakeOut.reserve(8);
        playedSeeds.reserve(16);
        box.min = Vector3(-1.0f, -1.0f, -1.0f);
        box.max = Vector3(1.0f, 1.0f, 1.0f);
        box.empty = false;
    }
    ~FakeInstance() override { world.destroyed++; }

    void setEffect(std::shared_ptr<vfx::VfxEffectAsset> effect) override { eff = std::move(effect); setEffectCalls++; }
    const std::shared_ptr<vfx::VfxEffectAsset>& effect() const override { return eff; }
    void setTransform(const Matrix4& m) override { transform = m; }
    void setSeed(uint32_t seed) override { seedValue = seed; }
    uint32_t seed() const override { return seedValue; }
    void setLoop(vfx::LoopMode mode) override { loopMode = mode; }
    void setRenderMode(vfx::RenderMode) override {}
    vfx::RenderMode resolvedRenderMode() const override { return vfx::RenderMode::Live; }
    void setTime(double seconds) override { t = seconds; setTimeCalls++; markerOut.clear(); shakeOut.clear(); }
    double time() const override { return t; }
    double duration() const override { return eff ? eff->document().duration : 0.0; }
    void restart() override { t = 0.0; playedSeeds.push_back(seedValue); }
    bool finished() const override { return eff && loopMode != vfx::LoopMode::On && t >= duration(); }
    bool setFloat(std::string_view name, float value) override { floats[std::string(name)] = value; return true; }
    bool setColor(std::string_view name, const Vector4& rgba) override { colors[std::string(name)] = rgba; return true; }
    bool setGradient(std::string_view, const Gradient&) override { return true; }
    void clearOverrides() override { clearOverridesCalls++; }
    bool setPathEndpoints(std::string_view id, const Vector3& from, const Vector3& to) override {
        endpoints[std::string(id)] = {from, to};
        return true;
    }
    bool setPathSpline(std::string_view id, const spline::SplineData& spline) override {
        splineStarts[std::string(id)] = spline.knot(0).position;
        return true;
    }
    bool clearPath(std::string_view id) override {
        clearedPaths++;
        endpoints.erase(std::string(id));
        return true;
    }
    // markers and shakes crossed going forward: (before, after]
    void update(const vfx::VfxUpdate& u) override {
        updates++;
        last = u;
        markerOut.clear();
        shakeOut.clear();
        const double before = t;
        t += u.dt;
        if (!eff || u.dt <= 0.0) return;
        for (const auto& marker : eff->document().markers.entries()) {
            if (marker.value.time > before && marker.value.time <= t) markerOut.push_back({marker.id, marker.value.time, marker.value.sound});
        }
        if (u.screenEffects && shakeAt >= 0.0f && shakeAt > before && shakeAt <= t) {
            vfx::VfxShakeStart shake;
            shake.amplitude = 0.2f;
            shake.duration = 0.3f;
            shake.radius = shakeRadius;
            shake.position = transform * Vector3(0.0f, 0.0f, 0.0f);
            shakeOut.push_back(shake);
        }
    }
    const vfx::FrameState& frame() const override { return frameState; }
    const std::vector<vfx::VfxShakeStart>& shakes() const override { return shakeOut; }
    const std::vector<vfx::VfxMarkerEvent>& markers() const override { return markerOut; }
    vfx::VfxBounds bounds() const override { return box; }
    bool hasDraws() const override { return eff && last.visible; }
    void fillQueueItem(vfx::VfxQueueItem& item) const override {
        item.drawable = const_cast<FakeInstance*>(this);
        item.bounds = AABB(box.min, box.max);
    }
    uint32_t particleCount() const override { return 0; }
    uint64_t stateHash() const override { return 0; }
    void setSoloLayer(int32_t) override {}
    void setLayerHidden(uint32_t, bool) override {}
    void drawVfx(vfx::VfxDrawContext&) override {}
};

std::unique_ptr<vfx::VfxInstance> makeFake() {
    auto instance = std::make_unique<FakeInstance>();
    world.made.push_back(instance.get());
    return instance;
}

std::shared_ptr<vfx::VfxEffectAsset> loadFake(const std::string& path, std::string* error) {
    auto it = world.effects.find(path);
    if (it == world.effects.end()) {
        if (error) *error = "no such file";
        return nullptr;
    }
    world.loads++;
    return it->second;
}

size_t warmNothing(const std::set<ShaderKey>&) { return 0; }
size_t countWarmUp(const std::set<ShaderKey>&) {
    world.warmUpRequests++;
    return 0;
}
void recordShake(Scene*, const vfx::VfxShakeStart& shake) { world.shakes.push_back(shake); }
void recordSound(Scene*, const std::string& sound, const Vector3& position) { world.sounds.emplace_back(sound, position); }

std::shared_ptr<FakeEffect> addEffect(const std::string& path, float duration) {
    auto effect = std::make_shared<FakeEffect>();
    effect->filePath = path;
    effect->doc.duration = duration;
    effect->doc.seed = 11;
    effect->doc.paths.set("flight", vfx::Path{});
    effect->doc.paths.set("swing", vfx::Path{});
    world.effects[path] = effect;
    return effect;
}

class VfxSystem : public ::testing::Test {
protected:
    void SetUp() override {
        world = FakeWorld();
        VfxSys::Services services;
        services.createInstance = &makeFake;
        services.loadEffect = &loadFake;
        services.warmUp = &warmNothing;
        services.startShake = &recordShake;
        services.playSound = &recordSound;
        VfxSys::setServices(services);
        VfxSys::setReduceFlashing(1.0f);
        addEffect("Effects/slash.vfx", 1.0f);
    }
    void TearDown() override {
        VfxSys::setServices(VfxSys::defaultServices());
        VfxSys::setReduceFlashing(1.0f);
        pixelart::HitStop::reset();
    }

    Entity addVisualEffect(Scene& scene, const VisualEffectComponent& component, const Matrix4& model = Matrix4()) {
        const Entity entity = scene.createEntity();
        Transform transform;
        transform.modelMatrix = model;
        scene.addComponent<Transform>(entity, transform);
        scene.addComponent<VisualEffectComponent>(entity, component);
        return entity;
    }

    static VisualEffectComponent slash(bool playOnAwake = true) {
        VisualEffectComponent component;
        component.effect = "Effects/slash.vfx";
        component.playOnAwake = playOnAwake;
        return component;
    }

    static FakeInstance* fakeOf(Scene& scene, Entity entity) {
        return static_cast<FakeInstance*>(scene.getSystem<VfxSys>()->getInstance(entity));
    }
};

// AC15: a keyed Time seeks the instance in Edit mode, shows it, and nothing advances
TEST_F(VfxSystem, KeyedTimeSeeks) {
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    system.setPaused(true);
    const Entity entity = addVisualEffect(scene, slash(false));
    system.update(kFrame);
    FakeInstance* fake = fakeOf(scene, entity);
    ASSERT_NE(fake, nullptr);
    EXPECT_EQ(fake->setTimeCalls, 0);
    EXPECT_TRUE(system.vfxQueueItems().empty()) << "Edit mode shows nothing until it is keyed or previewed";

    // what the visualeffect.time row does when a clip writes it
    VisualEffectComponent& component = scene.getComponent<VisualEffectComponent>(entity);
    // Time is a float field: the instance seeks to that float's exact value
    component.time = 0.4f;
    component.timeKeyed = true;
    system.update(kFrame);
    EXPECT_DOUBLE_EQ(fake->t, (double)0.4f);
    EXPECT_EQ(fake->setTimeCalls, 1);
    EXPECT_EQ(fake->last.dt, 0.0) << "Edit mode does not advance";
    EXPECT_EQ(system.vfxQueueItems().size(), 1u) << "the sought frame shows";
    EXPECT_FALSE(component.timeKeyed);

    system.update(kFrame);
    EXPECT_DOUBLE_EQ(fake->t, (double)0.4f) << "it holds the keyed time";
    EXPECT_FLOAT_EQ(component.time, 0.4f) << "Edit mode never writes the saved Time";

    // Drive Time in Play: the effect shows Time, which only the clip moves
    system.setPaused(false);
    component.driveTime = true;
    component.time = 0.7f;
    system.update(kFrame);
    EXPECT_DOUBLE_EQ(fake->t, (double)0.7f);
    EXPECT_EQ(fake->last.dt, 0.0);
}

// AC16: a world hit-stop freezes an instance; a Hit Stop Exempt one, or a spawn exempt from
// hit-stop, keeps playing on the unfrozen delta
TEST_F(VfxSystem, HonoursHitStop) {
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity frozen = addVisualEffect(scene, slash());
    const Entity exempt = addVisualEffect(scene, slash());
    scene.addComponent<HitStopExemptComponent>(exempt, HitStopExemptComponent{});
    VfxSpawnOptions plain;
    VfxSpawnOptions exemptSpawn;
    exemptSpawn.exemptFromHitStop = true;
    const VfxSpawnHandle plainHandle = system.spawn("Effects/slash.vfx", plain);
    const VfxSpawnHandle exemptHandle = system.spawn("Effects/slash.vfx", exemptSpawn);
    system.update(0.0);
    ASSERT_NE(fakeOf(scene, frozen), nullptr);
    ASSERT_NE(fakeOf(scene, exempt), nullptr);

    pixelart::HitStop::play(1.0f);
    // the engine's frame: the world's delta is the frozen one (0)
    pixelart::HitStop::beginFrame(kFrame, kFrame);
    system.update(0.0);
    EXPECT_DOUBLE_EQ(fakeOf(scene, frozen)->t, 0.0);
    EXPECT_NEAR(fakeOf(scene, exempt)->t, kFrame, 1e-9);
    EXPECT_DOUBLE_EQ(plainHandle.getTime(), 0.0);
    EXPECT_NEAR(exemptHandle.getTime(), kFrame, 1e-9);
}

// AC17: Endpoints reach the instance as two points; a Spline binding sends the Spline in world
// space; a binding taken away clears its path
TEST_F(VfxSystem, PathBindings) {
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity splineEntity = scene.createEntity();
    Transform splineTransform;
    splineTransform.modelMatrix = Matrix4::translateMatrix(Vector3(10.0f, 0.0f, 0.0f));
    scene.addComponent<Transform>(splineEntity, splineTransform);
    SplineComponent splineComponent;
    spline::SplineKnot a;
    a.position = Vector3(1.0f, 2.0f, 0.0f);
    spline::SplineKnot b;
    b.position = Vector3(4.0f, 2.0f, 0.0f);
    splineComponent.spline.setKnots({a, b});
    scene.addComponent<SplineComponent>(splineEntity, splineComponent);

    VisualEffectComponent component = slash();
    VisualEffectPathBinding endpoints;
    endpoints.path = "flight";
    endpoints.mode = VisualEffectPathMode::Endpoints;
    endpoints.from = Vector3(1.0f, 0.0f, 0.0f);
    endpoints.to = Vector3(5.0f, 0.0f, 0.0f);
    VisualEffectPathBinding follow;
    follow.path = "swing";
    follow.mode = VisualEffectPathMode::Spline;
    follow.spline = splineEntity;
    component.paths = {endpoints, follow};
    const Entity entity = addVisualEffect(scene, component);
    system.update(kFrame);

    FakeInstance* fake = fakeOf(scene, entity);
    ASSERT_NE(fake, nullptr);
    ASSERT_EQ(fake->endpoints.count("flight"), 1u);
    EXPECT_EQ(fake->endpoints["flight"].first, Vector3(1.0f, 0.0f, 0.0f));
    EXPECT_EQ(fake->endpoints["flight"].second, Vector3(5.0f, 0.0f, 0.0f));
    ASSERT_EQ(fake->splineStarts.count("swing"), 1u);
    EXPECT_EQ(fake->splineStarts["swing"], Vector3(11.0f, 2.0f, 0.0f)) << "the Spline's knots in world space";

    // the Spline's GameObject moves: the instance follows it
    scene.getComponent<Transform>(splineEntity).modelMatrix = Matrix4::translateMatrix(Vector3(20.0f, 0.0f, 0.0f));
    system.update(kFrame);
    EXPECT_EQ(fake->splineStarts["swing"], Vector3(21.0f, 2.0f, 0.0f));

    scene.getComponent<VisualEffectComponent>(entity).paths[0].mode = VisualEffectPathMode::Authored;
    system.update(kFrame);
    EXPECT_EQ(fake->endpoints.count("flight"), 0u) << "back to the authored path";
}

// docs/specs/particle-limits-paths-skinned-shape.md R7, AC6: an Endpoints end that follows a
// GameObject is that object's transform applied to From / To, sent again when the object moves
TEST_F(VfxSystem, PathBindingsFollowObjects) {
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity hand = scene.createEntity();
    Transform handTransform;
    handTransform.modelMatrix = Matrix4::translateMatrix(Vector3(3.0f, 0.0f, 0.0f));
    scene.addComponent<Transform>(hand, handTransform);

    VisualEffectComponent component = slash();
    VisualEffectPathBinding endpoints;
    endpoints.path = "flight";
    endpoints.mode = VisualEffectPathMode::Endpoints;
    endpoints.from = Vector3(0.0f, 1.0f, 0.0f);
    endpoints.fromObject = hand;
    endpoints.to = Vector3(5.0f, 0.0f, 0.0f);
    component.paths = {endpoints};
    const Entity entity = addVisualEffect(scene, component);
    system.update(kFrame);

    FakeInstance* fake = fakeOf(scene, entity);
    ASSERT_NE(fake, nullptr);
    ASSERT_EQ(fake->endpoints.count("flight"), 1u);
    EXPECT_EQ(fake->endpoints["flight"].first, Vector3(3.0f, 1.0f, 0.0f)) << "From in the object's space";
    EXPECT_EQ(fake->endpoints["flight"].second, Vector3(5.0f, 0.0f, 0.0f)) << "To without an object: a world point";

    scene.getComponent<Transform>(hand).modelMatrix = Matrix4::translateMatrix(Vector3(-2.0f, 0.0f, 0.0f));
    system.update(kFrame);
    EXPECT_EQ(fake->endpoints["flight"].first, Vector3(-2.0f, 1.0f, 0.0f)) << "the moved object moves the end";
}

// AC18: a marker fires its handler and Sound Event once, at the instance, when crossed going
// forward, and never on a seek
TEST_F(VfxSystem, MarkersFireForwardOnly) {
    std::shared_ptr<FakeEffect> effect = world.effects["Effects/slash.vfx"];
    vfx::Marker impact;
    impact.time = 0.1f;
    impact.sound = "Sounds/hit.soundevent";
    effect->doc.markers.set("impact", impact);

    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity entity = addVisualEffect(scene, slash(), Matrix4::translateMatrix(Vector3(3.0f, 4.0f, 5.0f)));
    int fired = 0;
    system.update(0.0);
    ASSERT_NE(system.getOnMarker(entity, "impact"), nullptr);
    system.getOnMarker(entity, "impact")->add("test", [&fired](const std::string& name) {
        EXPECT_EQ(name, "impact");
        fired++;
    });

    for (int i = 0; i < 4; i++) system.update(0.05);
    EXPECT_EQ(fired, 1);
    ASSERT_EQ(world.sounds.size(), 1u);
    EXPECT_EQ(world.sounds[0].first, "Sounds/hit.soundevent");
    EXPECT_EQ(world.sounds[0].second, Vector3(3.0f, 4.0f, 5.0f));

    // seeks back and over the marker fire nothing
    system.seek(entity, 0.0);
    system.update(0.0);
    system.seek(entity, 0.5);
    system.update(0.0);
    VisualEffectComponent& component = scene.getComponent<VisualEffectComponent>(entity);
    component.time = 0.05f;
    component.timeKeyed = true;
    system.update(0.0);
    component.time = 0.3f;
    component.timeKeyed = true;
    system.update(0.0);
    EXPECT_EQ(fired, 1);
    EXPECT_EQ(world.sounds.size(), 1u);
}

// AC19 (the CPU half): a Screen layer's shake starts once with its radius at the instance; every
// instance gets the frame's flash scale; Screen Effects off drops the shake
TEST_F(VfxSystem, ScreenRouting) {
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity loud = addVisualEffect(scene, slash(), Matrix4::translateMatrix(Vector3(2.0f, 0.0f, 0.0f)));
    VisualEffectComponent quietComponent = slash();
    quietComponent.screenEffects = false;
    const Entity quiet = addVisualEffect(scene, quietComponent);
    system.update(0.0);
    FakeInstance* loudFake = fakeOf(scene, loud);
    FakeInstance* quietFake = fakeOf(scene, quiet);
    ASSERT_NE(loudFake, nullptr);
    ASSERT_NE(quietFake, nullptr);
    loudFake->shakeAt = 0.1f;
    loudFake->shakeRadius = 3.0f;
    quietFake->shakeAt = 0.1f;
    quietFake->shakeRadius = 3.0f;

    for (int i = 0; i < 4; i++) system.update(0.05);
    ASSERT_EQ(world.shakes.size(), 1u) << "one shake, the quiet instance's dropped";
    EXPECT_FLOAT_EQ(world.shakes[0].radius, 3.0f);
    EXPECT_EQ(world.shakes[0].position, Vector3(2.0f, 0.0f, 0.0f));
    EXPECT_TRUE(loudFake->last.screenEffects);
    EXPECT_FALSE(quietFake->last.screenEffects);
    EXPECT_FLOAT_EQ(loudFake->last.flashScale, 1.0f);
    EXPECT_FLOAT_EQ(quietFake->last.flashScale, 1.0f);
}

// AC20: Reduce Flashing scales every instance's flashes: 0 removes them
TEST_F(VfxSystem, ReduceFlashing) {
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity entity = addVisualEffect(scene, slash());
    VfxSys::setReduceFlashing(0.0f);
    system.update(kFrame);
    FakeInstance* fake = fakeOf(scene, entity);
    ASSERT_NE(fake, nullptr);
    EXPECT_FLOAT_EQ(fake->last.flashScale, 0.0f);
    VfxSys::setReduceFlashing(0.5f);
    system.update(kFrame);
    EXPECT_FLOAT_EQ(fake->last.flashScale, 0.5f);
    VfxSys::setReduceFlashing(4.0f);
    EXPECT_FLOAT_EQ(VfxSys::getReduceFlashing(), 1.0f) << "clamped to 0..1";
}

// R35: the project's Reduce Flashing reaches a game through game.json (PlayerConfig) and
// applySettings' VisualEffect::setReduceFlashing: 0 removes every flash
TEST_F(VfxSystem, ReduceFlashingProjectSetting) {
    player::PlayerConfig config;
    std::string error;
    player::PlayerConfig unset;
    ASSERT_TRUE(player::PlayerConfig::fromJson(config.toJson(), unset, error)) << error;
    EXPECT_FALSE(config.toJson().contains("vfx")) << "a game at the default keeps its file";
    EXPECT_FLOAT_EQ(unset.vfxReduceFlashing, 1.0f);
    config.vfxReduceFlashing = 0.0f;
    player::PlayerConfig read;
    ASSERT_TRUE(player::PlayerConfig::fromJson(config.toJson(), read, error)) << error;
    EXPECT_FLOAT_EQ(read.vfxReduceFlashing, 0.0f);

    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity entity = addVisualEffect(scene, slash());
    VisualEffect::setReduceFlashing(read.vfxReduceFlashing);
    system.update(kFrame);
    FakeInstance* fake = fakeOf(scene, entity);
    ASSERT_NE(fake, nullptr);
    EXPECT_FLOAT_EQ(fake->last.flashScale, 0.0f);
    EXPECT_FLOAT_EQ(VisualEffect::getReduceFlashing(), 0.0f) << "what Lua's VisualEffect.reduceFlashing reads, and may override";
}

// AC12: a spawn that ended gives its instance to the next spawn of that effect: no new instance,
// no load and no allocation after warm-up
TEST_F(VfxSystem, SpawnsAreRecycled) {
    addEffect("Effects/spark.vfx", 0.1f);
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    VfxSpawnOptions options;
    // held outside the counted play: a 17-character literal would allocate its std::string there
    const std::string sparkPath = "Effects/spark.vfx";
    auto playOnce = [&]() {
        VfxSpawnHandle handle = system.spawn(sparkPath, options);
        EXPECT_TRUE(handle.isPlaying());
        for (int i = 0; i < 20 && handle.isPlaying(); i++) system.update(0.05);
        EXPECT_FALSE(handle.isPlaying()) << "freed when it ends";
    };
    playOnce();
    playOnce();
    EXPECT_EQ(system.getSpawnInstanceCount(), 1u);
    EXPECT_EQ(world.made.size(), 1u);
    EXPECT_EQ(world.loads, 1);
    EXPECT_EQ(system.getSpawnCount(), 0u);

    testsupport::ThreadAllocationCount allocations;
    playOnce();
    if (testsupport::countsAllocations()) {
        EXPECT_EQ(allocations.count(), 0u) << "a recycled spawn allocates nothing";
    }
}

// AC51: a spawned instance ends with its parent and with its scene
TEST_F(VfxSystem, SpawnOwnership) {
    VfxSpawnHandle orphan;
    VfxSpawnHandle followed;
    {
        auto scene = std::make_unique<Scene>();
        VfxSys& system = *scene->getSystem<VfxSys>();
        const Entity parent = scene->createEntity();
        Transform parentTransform;
        parentTransform.modelMatrix = Matrix4::translateMatrix(Vector3(0.0f, 5.0f, 0.0f));
        scene->addComponent<Transform>(parent, parentTransform);

        VfxSpawnOptions withParent;
        withParent.parent = parent;
        withParent.position = Vector3(1.0f, 0.0f, 0.0f);
        followed = system.spawn("Effects/slash.vfx", withParent);
        orphan = system.spawn("Effects/slash.vfx", VfxSpawnOptions());
        system.update(kFrame);
        EXPECT_TRUE(followed.isPlaying());
        EXPECT_EQ(world.made[0]->transform * Vector3(0.0f, 0.0f, 0.0f), Vector3(1.0f, 5.0f, 0.0f)) << "it follows its parent";

        scene->destroyEntity(parent);
        system.update(kFrame);
        EXPECT_FALSE(followed.isPlaying()) << "it ends with its parent";
        EXPECT_TRUE(orphan.isPlaying());
    }
    EXPECT_FALSE(orphan.isValid()) << "it ends with its scene";
    EXPECT_FALSE(orphan.isPlaying());
    EXPECT_EQ(world.destroyed, 2) << "both instances freed with the scene";
}

// R25: the GameObject's world matrix reaches the instance every frame
TEST_F(VfxSystem, TransformApplies) {
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Matrix4 model = Matrix4::composeTRS(Vector3(1.0f, 2.0f, 3.0f), Quaternion(), Vector3(2.0f, 2.0f, 2.0f));
    const Entity entity = addVisualEffect(scene, slash(), model);
    system.update(kFrame);
    ASSERT_NE(fakeOf(scene, entity), nullptr);
    EXPECT_TRUE(fakeOf(scene, entity)->transform == model);

    const Matrix4 moved = Matrix4::translateMatrix(Vector3(-4.0f, 0.0f, 0.0f));
    scene.getComponent<Transform>(entity).modelMatrix = moved;
    system.update(kFrame);
    EXPECT_TRUE(fakeOf(scene, entity)->transform == moved);
}

// AC50: Auto Random Seed gives each play its own seed; a fixed Seed repeats; 0 is the effect's
TEST_F(VfxSystem, SeedsPerPlay) {
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity autoSeeded = addVisualEffect(scene, slash(false));
    VisualEffectComponent fixedComponent = slash(false);
    fixedComponent.autoRandomSeed = false;
    fixedComponent.seed = 7;
    const Entity fixed = addVisualEffect(scene, fixedComponent);
    VisualEffectComponent documentComponent = slash(false);
    documentComponent.autoRandomSeed = false;
    const Entity documentSeeded = addVisualEffect(scene, documentComponent);

    for (Entity entity : {autoSeeded, fixed, documentSeeded}) {
        system.play(entity);
        system.play(entity);
    }
    const std::vector<uint32_t>& autoSeeds = fakeOf(scene, autoSeeded)->playedSeeds;
    ASSERT_EQ(autoSeeds.size(), 2u);
    EXPECT_NE(autoSeeds[0], autoSeeds[1]);
    EXPECT_EQ(fakeOf(scene, fixed)->playedSeeds, (std::vector<uint32_t>{7u, 7u}));
    EXPECT_EQ(fakeOf(scene, documentSeeded)->playedSeeds, (std::vector<uint32_t>{11u, 11u}));
}

// AC50 (R36): outside every camera an instance still advances and fires markers, but prepares
// nothing and queues no item; a culled Simulation Culling freezes it
TEST_F(VfxSystem, CulledAdvancesTimeOnly) {
    std::shared_ptr<FakeEffect> effect = world.effects["Effects/slash.vfx"];
    vfx::Marker impact;
    impact.time = 0.05f;
    impact.sound = "Sounds/hit.soundevent";
    effect->doc.markers.set("impact", impact);

    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity cameraEntity = scene.createEntity();
    scene.addComponent<Transform>(cameraEntity, Transform());
    scene.addComponent<CameraComponent>(cameraEntity, CameraComponent());
    // every camera looks at x >= 100 only (Plane(normal, c) is the plane normal . p = c)
    auto cameras = scene.getComponentArray<CameraComponent>();
    for (size_t i = 0; i < cameras->size(); i++) cameras->getComponentFromIndex(i).frustumPlanes[0] = Plane(Vector3(1.0f, 0.0f, 0.0f), 100.0f);

    const Entity entity = addVisualEffect(scene, slash());
    system.update(0.0);
    system.update(0.1);
    FakeInstance* fake = fakeOf(scene, entity);
    ASSERT_NE(fake, nullptr);
    EXPECT_NEAR(fake->t, 0.1, 1e-9) << "time advances";
    EXPECT_FALSE(fake->last.visible) << "it prepares nothing";
    EXPECT_TRUE(system.vfxQueueItems().empty());
    EXPECT_EQ(world.sounds.size(), 1u) << "the marker fires";

    SimulationCullingComponent culling;
    culling.state = SimulationState::Culled;
    scene.addComponent<SimulationCullingComponent>(entity, culling);
    system.update(0.1);
    EXPECT_NEAR(fake->t, 0.1, 1e-9) << "a culled simulation freezes it";
}

// R36: Simulation Culling acts as it does on an Animator: Reduced plays at the full rate and
// draws; Culled freezes the clock (no marker fires) but the frozen frame still draws; Full resumes
TEST_F(VfxSystem, SimulationCullingFreezesWithoutHiding) {
    std::shared_ptr<FakeEffect> effect = world.effects["Effects/slash.vfx"];
    vfx::Marker impact;
    impact.time = 0.25f;
    impact.sound = "Sounds/hit.soundevent";
    effect->doc.markers.set("impact", impact);

    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    const Entity entity = addVisualEffect(scene, slash());
    SimulationCullingComponent culling;
    culling.state = SimulationState::Reduced;
    scene.addComponent<SimulationCullingComponent>(entity, culling);
    system.update(0.0);
    system.update(0.1);
    FakeInstance* fake = fakeOf(scene, entity);
    ASSERT_NE(fake, nullptr);
    EXPECT_NEAR(fake->t, 0.1, 1e-9) << "Reduced plays every frame at the full rate";
    EXPECT_TRUE(fake->last.visible);
    EXPECT_EQ(system.vfxQueueItems().size(), 1u);

    scene.getComponent<SimulationCullingComponent>(entity).state = SimulationState::Culled;
    system.update(0.2);
    EXPECT_NEAR(fake->t, 0.1, 1e-9) << "Culled freezes the clock";
    EXPECT_TRUE(world.sounds.empty()) << "a frozen effect crosses no marker";
    EXPECT_TRUE(fake->last.visible) << "the frozen frame still draws";
    EXPECT_EQ(system.vfxQueueItems().size(), 1u);

    scene.getComponent<SimulationCullingComponent>(entity).state = SimulationState::Full;
    system.update(0.2);
    EXPECT_NEAR(fake->t, 0.3, 1e-9) << "Full resumes where it froze";
    EXPECT_EQ(world.sounds.size(), 1u);
}

// R56, R105: a hot reload replaces the shared effect's document (its revision bumps): the system
// requests the new revision's variants and sees its new Impact Frame without loading it again
TEST_F(VfxSystem, ReloadedEffectIsWarmedAndScannedAgain) {
    VfxSys::Services services = VfxSys::getServices();
    services.warmUp = &countWarmUp;
    VfxSys::setServices(services);
    std::shared_ptr<FakeEffect> effect = world.effects["Effects/slash.vfx"];

    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    addVisualEffect(scene, slash());
    system.update(kFrame);
    system.update(kFrame);
    EXPECT_FALSE(system.mayDrawImpactFrames());
    const int warmedBefore = world.warmUpRequests;

    vfx::VfxDocument next = effect->doc;
    vfx::Layer overlay;
    overlay.id = "impact";
    overlay.name = "impact";
    overlay.type = vfx::LayerType::Overlay;
    overlay.duration = vfx::layerDefaultDuration(vfx::LayerType::Overlay);
    ASSERT_TRUE(vfx::setValue(overlay, "kind", vfx::tokenValue("impactFrame")).ok);
    next.layers.set("impact", overlay);
    // what VfxEffectAsset::reload does to the asset every holder shares
    effect->setDocument(next);
    system.update(kFrame);
    EXPECT_TRUE(system.mayDrawImpactFrames()) << "the reloaded revision has an Impact Frame";
    EXPECT_GT(world.warmUpRequests, warmedBefore) << "the reloaded revision's variants are requested";
    EXPECT_EQ(world.loads, 1) << "the shared asset changed: nothing loads again";
}

// AC49: overrides and exposed values reach the instance as values: the effect is never replaced
TEST_F(VfxSystem, ExposedValuesRebuildNothing) {
    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    VisualEffectComponent component = slash();
    VisualEffectOverride power;
    power.name = "power";
    power.type = "float";
    power.value = 1.5f;
    VisualEffectOverride tint;
    tint.name = "tint";
    tint.type = "color";
    tint.color = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
    component.overrides = {power, tint};
    const Entity entity = addVisualEffect(scene, component);
    system.update(kFrame);
    FakeInstance* fake = fakeOf(scene, entity);
    ASSERT_NE(fake, nullptr);
    EXPECT_FLOAT_EQ(fake->floats["power"], 1.5f);
    EXPECT_EQ(fake->colors["tint"], Vector4(1.0f, 0.0f, 0.0f, 1.0f));

    const int overridesSent = fake->clearOverridesCalls;
    system.update(kFrame);
    EXPECT_EQ(fake->clearOverridesCalls, overridesSent) << "unchanged overrides are not sent again";
    for (int i = 0; i < 10; i++) {
        scene.getComponent<VisualEffectComponent>(entity).overrides[0].value = 0.1f * (float)i;
        system.update(kFrame);
        EXPECT_TRUE(system.setFloat(entity, "speed", (float)i));
    }
    EXPECT_FLOAT_EQ(fake->floats["power"], 0.9f);
    EXPECT_FLOAT_EQ(fake->floats["speed"], 9.0f);
    EXPECT_EQ(fake->setEffectCalls, 1) << "the effect was bound once";
    EXPECT_EQ(world.loads, 1);
}

// real effects for AutoRenderMode, by path: one with a current bake held in memory, one without
std::map<std::string, std::shared_ptr<vfx::VfxEffectAsset>> autoModeEffects;

std::shared_ptr<vfx::VfxEffectAsset> loadAutoModeEffect(const std::string& path, std::string* error) {
    auto it = autoModeEffects.find(path);
    if (it == autoModeEffects.end()) {
        if (error) *error = "no such file";
        return nullptr;
    }
    return it->second;
}

std::shared_ptr<vfx::VfxEffectAsset> autoModeEffect(bool baked) {
    vfx::VfxDocument doc;
    doc.duration = 1.0f;
    vfx::Layer mesh;
    mesh.id = "m";
    mesh.name = "m";
    mesh.type = vfx::LayerType::Mesh;
    mesh.order = 0;
    mesh.start.seconds = 0.0f;
    mesh.duration = 1.0f;
    doc.layers.set("m", mesh);
    std::shared_ptr<vfx::VfxEffectAsset> asset = vfx::VfxEffectAsset::fromDocument(doc);
    if (baked) {
        vfx::BakedSheet sheet;
        sheet.image = "auto-mode-baked.png";
        sheet.width = 64;
        sheet.height = 64;
        sheet.cellWidth = 64;
        sheet.cellHeight = 64;
        sheet.sourceWidth = 64;
        sheet.sourceHeight = 64;
        sheet.cells.push_back({0, 0, 64, 64});
        sheet.frames.push_back(0);
        vfx::VfxEffectData* data = dynamic_cast<vfx::VfxEffectData*>(asset.get());
        if (data) data->setBakedSheet(sheet, std::make_shared<Texture>(std::string("auto-mode-baked.png")));
    }
    return asset;
}

// AC26 (R37): the real instance behind the system; a component's Render Mode Auto plays Baked only
// on the Low device tier with a current bake, Live on any other tier, with no tier applied (the
// editor without a simulated device) and without a bake; Live and Baked are what they say
TEST_F(VfxSystem, AutoRenderMode) {
    QualityResolver::reset();
    autoModeEffects.clear();
    autoModeEffects["Effects/baked.vfx"] = autoModeEffect(true);
    autoModeEffects["Effects/live.vfx"] = autoModeEffect(false);
    ASSERT_TRUE(autoModeEffects["Effects/baked.vfx"]->hasCurrentBake());
    ASSERT_FALSE(autoModeEffects["Effects/live.vfx"]->hasCurrentBake());
    VfxSys::Services services = VfxSys::getServices();
    services.createInstance = &vfx::VfxInstance::create;
    services.loadEffect = &loadAutoModeEffect;
    VfxSys::setServices(services);

    Scene scene;
    VfxSys& system = *scene.getSystem<VfxSys>();
    VisualEffectComponent withBake;
    withBake.effect = "Effects/baked.vfx";
    withBake.renderMode = VisualEffectRenderMode::Auto;
    VisualEffectComponent withoutBake = withBake;
    withoutBake.effect = "Effects/live.vfx";
    const Entity baked = addVisualEffect(scene, withBake);
    const Entity unbaked = addVisualEffect(scene, withoutBake);
    system.update(kFrame);
    vfx::VfxInstance* bakedInstance = system.getInstance(baked);
    vfx::VfxInstance* unbakedInstance = system.getInstance(unbaked);
    ASSERT_NE(bakedInstance, nullptr);
    ASSERT_NE(unbakedInstance, nullptr);

    EXPECT_EQ(bakedInstance->resolvedRenderMode(), vfx::RenderMode::Live) << "no tier applied";
    const struct { DeviceTier tier; vfx::RenderMode expected; const char* name; } tiers[] = {
        {DeviceTier::Low, vfx::RenderMode::Baked, "Low"},
        {DeviceTier::Medium, vfx::RenderMode::Live, "Medium"},
        {DeviceTier::High, vfx::RenderMode::Live, "High"},
        {DeviceTier::Ultra, vfx::RenderMode::Live, "Ultra"},
    };
    for (const auto& tier : tiers) {
        SCOPED_TRACE(tier.name);
        QualityResolver::setTier(tier.tier);
        system.update(kFrame);
        EXPECT_EQ(bakedInstance->resolvedRenderMode(), tier.expected);
        EXPECT_EQ(unbakedInstance->resolvedRenderMode(), vfx::RenderMode::Live) << "no current bake: Live";
    }

    // the component's own modes on the Low tier
    QualityResolver::setTier(DeviceTier::Low);
    scene.getComponent<VisualEffectComponent>(baked).renderMode = VisualEffectRenderMode::Live;
    system.update(kFrame);
    EXPECT_EQ(bakedInstance->resolvedRenderMode(), vfx::RenderMode::Live) << "Live stays Live";
    QualityResolver::setTier(DeviceTier::High);
    scene.getComponent<VisualEffectComponent>(baked).renderMode = VisualEffectRenderMode::Baked;
    system.update(kFrame);
    EXPECT_EQ(bakedInstance->resolvedRenderMode(), vfx::RenderMode::Baked) << "Baked plays its bake on any tier";

    QualityResolver::reset();
}

}  // namespace VfxSystemTest_cpp
