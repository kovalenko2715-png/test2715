// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Camera shake (spec 14, tests 1-10 and section 13): the noise, the MilkShake timeline and
// formulas, scales and shakeAt, trauma, the view offset (the Transform untouched), 2D, scaled and
// unscaled time, lifetime, transform mode, the .shake format and pool, the Lua API, the budget;
// section 14, the VFX envelope curve (docs/specs/VFX-visual-effects.md R34, R104, AC21).

#include <gtest/gtest.h>

#include "CameraTestSupport.h"

#include "Engine.h"
#include "Scene.h"
#include "camera/CameraShake.h"
#include "camera/ShakeInstance.h"
#include "camera/ShakePreset.h"
#include "camera/ShakePresets.h"
#include "camera/ShakerRuntime.h"
#include "component/CameraComponent.h"
#include "component/ImageComponent.h"
#include "component/RectTransformComponent.h"
#include "component/Transform.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/UIComponent.h"
#include "math/Curve.h"
#include "math/Noise.h"
#include "object/CameraShaker.h"
#include "component/CameraFollowComponent.h"
#include "pool/ShakePresetPool.h"
#include "script/LuaBinding.h"
#include "subsystem/CameraControlSystem.h"
#include "subsystem/RenderSystem.h"

#include "lua.hpp"
#include "support/AllocationCounter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace CameraShakeTest_cpp {

using namespace jasperengine;
using namespace jasperengine::camera;

namespace {

    constexpr float SHAKE_DT = 1.0f / 60.0f;

    ShakePreset cameraShakePreset(ShakeType type, float strength, float roughness, float fadeIn, float fadeOut,
                       Vector3 cameraShakePosition = Vector3(1, 1, 1), Vector3 rotation = Vector3(1, 1, 1)){
        ShakePreset p;
        p.type = type;
        p.strength = strength;
        p.roughness = roughness;
        p.fadeIn = fadeIn;
        p.fadeOut = fadeOut;
        p.positionInfluence = cameraShakePosition;
        p.rotationInfluence = rotation;
        return p;
    }

    float N(float x, float y){
        return (perlinNoise(x, y) - 0.5f) * 2.0f;
    }

    void expectMatrixNear(const Matrix4& a, const Matrix4& b, float tolerance){
        for (int c = 0; c < 4; c++){
            for (int r = 0; r < 4; r++){
                EXPECT_NEAR(a[c][r], b[c][r], tolerance) << "column " << c << " row " << r;
            }
        }
    }

    class Shake : public ::testing::Test {
    protected:
        void SetUp() override {
            cameratest::takeWarnings();
            Engine::setScene(&scene);
        }
        void TearDown() override {
            Engine::removeScene(&scene);
        }

        Entity camera(Vector3 cameraShakePosition = Vector3(0, 0, 10), CameraType type = CameraType::CAMERA_PERSPECTIVE){
            Entity entity = scene.createEntity();
            Transform transform;
            transform.position = cameraShakePosition;
            scene.addComponent<Transform>(entity, transform);
            CameraComponent cameraComponent;
            cameraComponent.type = type;
            cameraComponent.useTarget = false;
            scene.addComponent<CameraComponent>(entity, cameraComponent);
            scene.addComponent<CameraShakerComponent>(entity, {});
            return entity;
        }

        CameraControlSystem& system(){ return *scene.getSystem<CameraControlSystem>(); }
        CameraShakerComponent& shaker(Entity entity){ return scene.getComponent<CameraShakerComponent>(entity); }
        CameraComponent& cameraOf(Entity entity){ return scene.getComponent<CameraComponent>(entity); }

        void step(float dt = SHAKE_DT, int count = 1, float unscaled = -1.0f){
            for (int i = 0; i < count; i++){
                system().step(dt, unscaled < 0.0f ? dt : unscaled);
            }
        }

        // what RenderSystem's camera loop does with the shaken camera
        void render(Entity entity){
            RenderSystem& render = *scene.getSystem<RenderSystem>();
            Transform& transform = scene.getComponent<Transform>(entity);
            render.updateTransform(transform, entity);
            render.updateCamera(cameraOf(entity), transform);
        }

        Scene scene;
    };

}

// ---- 1. noise

TEST(ShakeNoise, RangeLatticeAndContinuity){
    float lo = 1.0f, hi = 0.0f;
    for (int i = 0; i < 100000; i++){
        const float x = (float)(i % 317) * 0.731f - 100.0f;
        const float y = (float)(i / 317) * 0.377f - 50.0f;
        const float v = perlinNoise(x, y);
        lo = std::min(lo, v);
        hi = std::max(hi, v);
        ASSERT_GE(v, 0.0f);
        ASSERT_LE(v, 1.0f);
    }
    // it spans most of the range, as Unity's Mathf.PerlinNoise
    EXPECT_LT(lo, 0.2f);
    EXPECT_GT(hi, 0.8f);
    for (int x = -20; x <= 20; x++){
        for (int y = -20; y <= 20; y++){
            EXPECT_FLOAT_EQ(perlinNoise((float)x, (float)y), 0.5f);
        }
    }
    float maxStep = 0.0f;
    for (int i = 0; i < 20000; i++){
        const float x = -50.0f + i * 0.01f;
        const float y = 3.3f + i * 0.0037f;
        maxStep = std::max(maxStep, std::fabs(perlinNoise(x + 0.01f, y) - perlinNoise(x, y)));
        maxStep = std::max(maxStep, std::fabs(perlinNoise(x, y + 0.01f) - perlinNoise(x, y)));
    }
    EXPECT_LT(maxStep, 0.05f);
}

// ---- 2. the fade timeline

TEST(ShakeTimeline, OneShotFadesInThenOutAndEnds){
    ShakeInstance instance(cameraShakePreset(ShakeType::OneShot, 1, 1, 0.05f, 1.0f), 3);
    int fullStep = -1, endStep = -1;
    float previousFade = 0.0f;
    bool decreased = false;
    for (int i = 1; i <= 200 && endStep < 0; i++){
        instance.step(SHAKE_DT);
        if (fullStep < 0 && instance.getFade() >= 1.0f) fullStep = i;
        if (fullStep > 0 && i > fullStep && instance.getFade() < previousFade) decreased = true;
        previousFade = instance.getFade();
        if (instance.isFinished()) endStep = i;
    }
    EXPECT_NEAR(fullStep * SHAKE_DT, 0.05f, SHAKE_DT + 1e-4f);
    EXPECT_TRUE(decreased);
    EXPECT_NEAR(endStep * SHAKE_DT, 1.05f, SHAKE_DT + 1e-4f);
}

TEST(ShakeTimeline, SustainedHoldsUntilStop){
    ShakeInstance instance(cameraShakePreset(ShakeType::Sustained, 1, 1, 0.1f, 2.0f), 3);
    for (int i = 0; i < 300; i++) instance.step(SHAKE_DT);
    EXPECT_EQ(instance.getState(), ShakeState::Sustained);
    EXPECT_FLOAT_EQ(instance.getFade(), 1.0f);
    instance.stop(0.5f);
    int steps = 0;
    while (!instance.isFinished() && steps < 1000){
        instance.step(SHAKE_DT);
        steps++;
    }
    EXPECT_NEAR(steps * SHAKE_DT, 0.5f, SHAKE_DT + 1e-4f);
}

TEST(ShakeTimeline, ZeroFadeInIsInstantAndZeroStepsChangeNothing){
    ShakeInstance instance(cameraShakePreset(ShakeType::Sustained, 1, 1, 0.0f, 0.0f), 3);
    instance.step(0.0f);
    EXPECT_EQ(instance.getState(), ShakeState::FadingIn);
    EXPECT_FLOAT_EQ(instance.getFade(), 0.0f);
    instance.step(SHAKE_DT);
    EXPECT_FLOAT_EQ(instance.getFade(), 1.0f);
    EXPECT_EQ(instance.getState(), ShakeState::Sustained);
    // a stop taken during a zero step is kept (MilkShake turned the shake Sustained again)
    instance.stop(1.0f);
    instance.step(0.0f);
    EXPECT_EQ(instance.getState(), ShakeState::FadingOut);
}

TEST(ShakeTimeline, UpdateReturnsTheOffsetBeforeTheStep){
    // MilkShake's UpdateShake: the first frame of a shake is still (fade 0)
    ShakeInstance instance(cameraShakePreset(ShakeType::Sustained, 1, 10, 0.0f, 0.0f), 42);
    ShakeOffset first = instance.update(SHAKE_DT);
    EXPECT_EQ(first.position, Vector3(0, 0, 0));
    EXPECT_EQ(first.rotation, Vector3(0, 0, 0));
    ShakeOffset expected = instance.getOffset();
    ShakeOffset second = instance.update(SHAKE_DT);
    EXPECT_EQ(second.position, expected.position);
    EXPECT_EQ(second.rotation, expected.rotation);
}

// ---- 3. MilkShake's formulas

TEST(ShakeFormula, MatchesMilkShake){
    const ShakePreset p = cameraShakePreset(ShakeType::Sustained, 0.7f, 30.0f, 0.0f, 0.0f, Vector3(1, 2, 3), Vector3(4, 5, 6));
    const int b = 100;
    const float t = 100.5f;
    const float strength = 0.7f;
    ShakeOffset offset = evaluateShake(p, b, t, strength);
    const float s1 = b / 2.0f, s2 = b / 3.0f, s3 = b / 4.0f;
    EXPECT_NEAR(offset.position.x, (perlinNoise(t + s1, (float)b) - 0.5f) * 2.0f * strength * 1.0f, 1e-6f);
    EXPECT_NEAR(offset.position.y, N((float)b, t) * strength * 2.0f, 1e-6f);
    EXPECT_NEAR(offset.position.z, N(s3 + t, b + t) * strength * 3.0f, 1e-6f);
    EXPECT_NEAR(offset.rotation.x, N(t - b, s3) * strength * 4.0f, 1e-6f);
    EXPECT_NEAR(offset.rotation.y, N((float)b, t + s2) * strength * 5.0f, 1e-6f);
    EXPECT_NEAR(offset.rotation.z, N(b + t, s1 + t) * strength * 6.0f, 1e-6f);

    // an instance of seed 100 at fade 1: its clock starts at b and moves by dt * roughness * fade
    ShakeInstance instance(p, b);
    EXPECT_FLOAT_EQ(instance.getNoiseTime(), 100.0f);
    instance.step(SHAKE_DT);                      // fade 0 -> 1: the clock moved with fade 0
    EXPECT_FLOAT_EQ(instance.getNoiseTime(), 100.0f);
    instance.step(SHAKE_DT);                      // 1/60 * 30 at fade 1
    EXPECT_NEAR(instance.getNoiseTime(), 100.5f, 1e-4f);
    ShakeOffset live = instance.getOffset();
    ShakeOffset reference = evaluateShake(p, b, instance.getNoiseTime(), 0.7f);
    EXPECT_NEAR(live.position.x, reference.position.x, 1e-6f);
    EXPECT_NEAR(live.rotation.z, reference.rotation.z, 1e-6f);
}

TEST(ShakeFormula, EulerOrderIsZThenXThenY){
    const Quaternion q = shakeEulerToQuaternion(Vector3(30, 40, 50));
    // Z first: rotate (1, 0, 0) by Z, then X, then Y
    auto axis = [](float degrees, const Vector3& a){
        const float h = degrees * 3.14159265f / 360.0f;
        return Quaternion(std::cos(h), a.x * std::sin(h), a.y * std::sin(h), a.z * std::sin(h));
    };
    const Vector3 v(1, 0.5f, -0.25f);
    const Vector3 expected = axis(40, Vector3(0, 1, 0)) * (axis(30, Vector3(1, 0, 0)) * (axis(50, Vector3(0, 0, 1)) * v));
    const Vector3 got = q * v;
    EXPECT_NEAR(got.x, expected.x, 1e-5f);
    EXPECT_NEAR(got.y, expected.y, 1e-5f);
    EXPECT_NEAR(got.z, expected.z, 1e-5f);
}

// ---- 4. scales and shakeAt

TEST(ShakeScales, StrengthAndRoughnessScales){
    const ShakePreset p = cameraShakePreset(ShakeType::Sustained, 1, 10, 0, 0);
    ShakeInstance a(p, 9), b(p, 9);
    b.strengthScale = 0.5f;
    b.roughnessScale = 2.0f;
    a.step(SHAKE_DT);
    b.step(SHAKE_DT);
    a.step(SHAKE_DT);
    b.step(SHAKE_DT);
    EXPECT_NEAR(b.getNoiseTime() - 9.0f, 2.0f * (a.getNoiseTime() - 9.0f), 1e-4f);
    ShakeInstance c(p, 9);
    c.strengthScale = 0.5f;
    c.step(SHAKE_DT);
    c.step(SHAKE_DT);
    EXPECT_NEAR(c.getOffset().position.x, 0.5f * a.getOffset().position.x, 1e-6f);
    EXPECT_NEAR(c.getOffset().rotation.y, 0.5f * a.getOffset().rotation.y, 1e-6f);
}

TEST_F(Shake, ShakeAtFallsOffWithDistance){
    Entity cam = camera(Vector3(0, 0, 0));
    EXPECT_NEAR(system().distanceScale(cam, shaker(cam), Vector3(5, 0, 0), 10.0f), 0.5f, 1e-6f);
    ShakeInstanceHandle half = CameraShake::shakeAt(Vector3(5, 0, 0), 10.0f, ShakeSource("explosion"));
    ASSERT_TRUE(half.isValid());
    EXPECT_NEAR(half.getStrengthScale(), 0.5f, 1e-6f);
    EXPECT_NEAR(half.getRoughnessScale(), 0.5f, 1e-6f);
    ShakeInstanceHandle none = CameraShake::shakeAt(Vector3(10, 0, 0), 10.0f, ShakeSource("explosion"));
    EXPECT_FALSE(none.isValid());
    EXPECT_EQ(shaker(cam).runtime->instances.size(), 1u);
}

// ---- 5. trauma

TEST(ShakeTrauma, ClampsDecaysAndUsesThePower){
    TraumaState trauma;
    trauma.add(0.5f);
    trauma.add(0.5f);
    trauma.add(0.5f);
    EXPECT_FLOAT_EQ(trauma.trauma, 1.0f);
    for (int i = 0; i < 30; i++) trauma.step(SHAKE_DT, 1.0f, 15.0f);
    EXPECT_NEAR(trauma.trauma, 0.5f, 1e-4f);
    trauma.trauma = 0.5f;
    const ShakeOffset atPower2 = trauma.getOffset(2.0f, Vector3(1, 1, 1), Vector3(1, 1, 1));
    const ShakeOffset atPower1 = trauma.getOffset(1.0f, Vector3(1, 1, 1), Vector3(1, 1, 1));
    // the same noise, amplitude 0.25 vs 0.5
    EXPECT_NEAR(atPower2.position.x, 0.5f * atPower1.position.x, 1e-6f);
    EXPECT_NEAR(atPower2.rotation.z, 0.5f * atPower1.rotation.z, 1e-6f);
    const float tau = trauma.clock, sT = trauma.seed;
    EXPECT_NEAR(atPower2.position.x, N(tau + 11, sT) * 0.25f, 1e-6f);
    EXPECT_NEAR(atPower2.rotation.y, N(sT + 7, tau + 53) * 0.25f, 1e-6f);
}

TEST_F(Shake, TraumaShakesTheCamera){
    Entity cam = camera();
    CameraShake::addTrauma(0.8f);
    bool shaken = false;
    for (int i = 0; i < 4; i++){
        step();
        shaken = shaken || cameraOf(cam).hasViewOffset;
    }
    EXPECT_TRUE(shaken);
    step(SHAKE_DT, 120);
    EXPECT_FLOAT_EQ(shaker(cam).runtime->trauma.trauma, 0.0f);
    step();
    EXPECT_FALSE(cameraOf(cam).hasViewOffset);
}

// ---- 6. the view offset leaves the Transform alone

TEST_F(Shake, ViewOffsetMovesTheViewNotTheTransform){
    for (bool useTarget : {false, true}){
        Entity cam = camera(Vector3(0, 0, 10));
        Entity reference = camera(Vector3(1, 0, 10));
        cameraOf(cam).useTarget = useTarget;
        cameraOf(reference).useTarget = useTarget;
        cameraOf(cam).target = Vector3(0, 0, 0);
        cameraOf(reference).target = Vector3(1, 0, 0);
        // the offset is forced: one unit along the camera's x
        cameraOf(cam).hasViewOffset = true;
        cameraOf(cam).viewOffsetPosition = Vector3(1, 0, 0);
        cameraOf(cam).viewOffsetRotation = Quaternion();
        render(cam);
        render(reference);
        expectMatrixNear(cameraOf(cam).viewMatrix, cameraOf(reference).viewMatrix, 1e-5f);
        EXPECT_EQ(scene.getComponent<Transform>(cam).position, Vector3(0, 0, 10));
        // a script moves the camera: the shake rides on the new pose the same frame
        scene.getComponent<Transform>(cam).position = Vector3(5, 0, 10);
        cameraOf(cam).target = Vector3(5, 0, 0);
        scene.getComponent<Transform>(reference).position = Vector3(6, 0, 10);
        cameraOf(reference).target = Vector3(6, 0, 0);
        render(cam);
        render(reference);
        expectMatrixNear(cameraOf(cam).viewMatrix, cameraOf(reference).viewMatrix, 1e-5f);
        scene.destroyEntity(cam);
        scene.destroyEntity(reference);
    }
}

TEST_F(Shake, ShakerSetsTheViewOffsetAndNeverTheTransform){
    Entity cam = camera(Vector3(0, 0, 10));
    Transform& transform = scene.getComponent<Transform>(cam);
    const Quaternion rotation = transform.rotation;
    ShakeOptions options;
    options.hasSeed = true;
    options.seed = 77;
    CameraShaker(&scene, cam).shake(ShakeSource("explosion"), options);
    step(SHAKE_DT, 5);
    EXPECT_TRUE(cameraOf(cam).hasViewOffset);
    EXPECT_EQ(cameraOf(cam).viewOffsetPosition, shaker(cam).runtime->offsetPosition);
    EXPECT_NE(shaker(cam).runtime->offsetPosition, Vector3(0, 0, 0));
    EXPECT_EQ(transform.position, Vector3(0, 0, 10));
    EXPECT_EQ(transform.rotation, rotation);
    render(cam);
    // the eye moved by the offset, the camera's own direction did not
    const Matrix4 inverse = cameraOf(cam).viewMatrix.inverse();
    const Vector3 eye = inverse * Vector3(0, 0, 0);
    EXPECT_GT((eye - Vector3(0, 0, 10)).length(), 1e-5f);
    // explosion: position influence z = 0, so the eye stays in the z = 10 plane of the camera
    EXPECT_NEAR(eye.z, 10.0f, 1e-4f);
}

TEST_F(Shake, ZeroStrengthLeavesNoOffset){
    Entity cam = camera();
    ShakePreset p = cameraShakePreset(ShakeType::Sustained, 0.0f, 10.0f, 0.0f, 0.0f);
    CameraShaker(&scene, cam).shake(ShakeSource(p));
    step(SHAKE_DT, 10);
    EXPECT_FALSE(cameraOf(cam).hasViewOffset);
    ShakeOptions zero;
    zero.strength = 0.0f;
    CameraShaker(&scene, cam).shake(ShakeSource("explosion"), zero);
    step(SHAKE_DT, 10);
    EXPECT_FALSE(cameraOf(cam).hasViewOffset);
}

// ---- 7. 2D

TEST_F(Shake, OrthographicCameraShakesXYAndRollInTenthsOfTheViewHeight){
    Entity cam = camera(Vector3(0, 0, 0), CameraType::CAMERA_ORTHO);
    cameraOf(cam).bottomClip = 0.0f;
    cameraOf(cam).topClip = 20.0f;
    cameraOf(cam).leftClip = 0.0f;
    cameraOf(cam).rightClip = 30.0f;
    CameraShaker(&scene, cam).shake(ShakeSource(cameraShakePreset(ShakeType::Sustained, 1.0f, 20.0f, 0.0f, 0.0f)));
    float maxX = 0.0f;
    for (int i = 0; i < 600; i++){
        step();
        const ShakerRuntime& runtime = *shaker(cam).runtime;
        maxX = std::max(maxX, std::fabs(runtime.offsetPosition.x));
        ASSERT_EQ(runtime.offsetPosition.z, 0.0f);
        ASSERT_EQ(runtime.offsetRotation.x, 0.0f);
        ASSERT_EQ(runtime.offsetRotation.y, 0.0f);
    }
    EXPECT_LE(maxX, 2.0f);
    EXPECT_GT(maxX, 0.2f);
    // it rolls about the view's centre
    EXPECT_EQ(cameraOf(cam).viewOffsetPivot, Vector3(15, 10, 0));
}

// ---- 8. scaled and unscaled time

TEST_F(Shake, TimeScaleZeroFreezesScaledShakesOnly){
    Entity cam = camera();
    CameraShaker shakerObject(&scene, cam);
    ShakeOptions scaledOptions;
    scaledOptions.hasSeed = true;
    scaledOptions.seed = 5;
    ShakeInstanceHandle scaled = shakerObject.shake(ShakeSource("drunk"), scaledOptions);
    step(SHAKE_DT, 3);
    // time scale 0: the scene delta is 0, the unscaled one goes on. The first frozen frame shows
    // the state the last step reached (MilkShake reports the state before each step), then it holds
    step(0.0f, 1, SHAKE_DT);
    const Vector3 frozen = shaker(cam).runtime->offsetRotation;
    step(0.0f, 6, SHAKE_DT);
    EXPECT_EQ(shaker(cam).runtime->offsetRotation, frozen);
    scaled.stop(0.0f);
    step(SHAKE_DT, 2);
    EXPECT_FALSE(scaled.isValid());

    ShakeOptions unscaledOptions;
    unscaledOptions.unscaled = 1;
    unscaledOptions.hasSeed = true;
    unscaledOptions.seed = 5;
    shakerObject.shake(ShakeSource("drunk"), unscaledOptions);
    step(SHAKE_DT, 3);
    const Vector3 before = shaker(cam).runtime->offsetRotation;
    step(0.0f, 6, SHAKE_DT);
    EXPECT_NE(shaker(cam).runtime->offsetRotation, before);
}

// ---- 9. lifetime

TEST_F(Shake, DestroyedShakerInvalidatesItsHandles){
    Entity cam = camera();
    ShakeInstanceHandle handle = CameraShake::shake(ShakeSource("earthquake"));
    ASSERT_TRUE(handle.isValid());
    EXPECT_EQ(handle.getCount(), 1);
    scene.destroyEntity(cam);
    EXPECT_FALSE(handle.isValid());
    EXPECT_TRUE(handle.isFinished());
    EXPECT_EQ(handle.getState(), "stopped");
    handle.stop();          // a no-op
    handle.setStrengthScale(3.0f);
    EXPECT_FLOAT_EQ(handle.getStrengthScale(), 0.0f);
}

TEST_F(Shake, DisablingClearsTheOffsetAndEnablingReplaysTheStartPreset){
    Entity cam = camera();
    shaker(cam).startPreset = "electrocute";
    bool shaken = false;
    for (int i = 0; i < 5; i++){
        step();
        shaken = shaken || cameraOf(cam).hasViewOffset;
    }
    ASSERT_TRUE(shaker(cam).runtime);
    EXPECT_EQ(shaker(cam).runtime->instances.size(), 1u);
    EXPECT_TRUE(shaken);
    shaker(cam).enabled = false;
    step();
    EXPECT_FALSE(cameraOf(cam).hasViewOffset);
    // the instance holds while disabled
    EXPECT_EQ(shaker(cam).runtime->instances.size(), 1u);
    shaker(cam).enabled = true;
    step();
    // the start shake held while disabled: it plays on, none is added (no pile-up)
    EXPECT_EQ(shaker(cam).runtime->instances.size(), 1u);
    // a deactivated GameObject is the same
    scene.setEntityActive(cam, false);
    step();
    EXPECT_FALSE(cameraOf(cam).hasViewOffset);
    scene.setEntityActive(cam, true);
    shaken = false;
    for (int i = 0; i < 3; i++){
        step();
        shaken = shaken || cameraOf(cam).hasViewOffset;
    }
    EXPECT_EQ(shaker(cam).runtime->instances.size(), 1u);
    EXPECT_TRUE(shaken);
    for (int i = 0; i < 10; i++){
        shaker(cam).enabled = false;
        step();
        shaker(cam).enabled = true;
        step();
    }
    EXPECT_EQ(shaker(cam).runtime->instances.size(), 1u) << "ten disable / enable cycles add nothing";
    // once the start shake is over, the next enable plays it again (Unity's OnEnable)
    CameraShaker(&scene, cam).stopAll(0.0f);
    step(SHAKE_DT, 2);
    EXPECT_EQ(shaker(cam).runtime->instances.size(), 0u);
    shaker(cam).enabled = false;
    step();
    shaker(cam).enabled = true;
    step();
    EXPECT_EQ(shaker(cam).runtime->instances.size(), 1u);
    EXPECT_EQ(shaker(cam).runtime->instances[0].presetName, "electrocute");
}

TEST_F(Shake, GlobalCallsSkipNonGlobalAndDisabledShakers){
    Entity a = camera();
    Entity b = camera();
    Entity c = camera();
    shaker(b).global = false;
    shaker(c).enabled = false;
    ShakeInstanceHandle handle = CameraShake::shake(ShakeSource("explosion"));
    EXPECT_EQ(handle.getCount(), 1);
    EXPECT_EQ(shaker(a).runtime->instances.size(), 1u);
    EXPECT_FALSE(shaker(b).runtime && !shaker(b).runtime->instances.empty());
    handle.pause();
    EXPECT_TRUE(handle.isPaused());
    EXPECT_EQ(handle.getState(), "paused");
    CameraShake::stopAll(0.0f);
    step(SHAKE_DT, 2);
    EXPECT_FALSE(handle.isValid());
}

TEST_F(Shake, UnknownPresetsWarnOnceAndShakeNothing){
    camera();
    cameratest::takeWarnings();
    EXPECT_FALSE(CameraShake::shake(ShakeSource("no_such_preset")).isValid());
    EXPECT_FALSE(CameraShake::shake(ShakeSource("no_such_preset")).isValid());
    EXPECT_FALSE(CameraShake::shake(ShakeSource("missing/file.shake")).isValid());
    std::vector<std::string> warnings = cameratest::takeWarnings();
    ASSERT_EQ(warnings.size(), 2u);
    EXPECT_NE(warnings[0].find("no_such_preset"), std::string::npos);
    EXPECT_NE(warnings[1].find("missing/file.shake"), std::string::npos);
}

TEST_F(Shake, TheInstanceCapDropsTheOldestOneShot){
    Entity cam = camera();
    CameraShaker shakerObject(&scene, cam);
    shakerObject.shake(ShakeSource("drunk"));
    for (int i = 0; i < 40; i++) shakerObject.shake(ShakeSource("explosion"));
    EXPECT_EQ(shakerObject.getInstanceCount(), (int)MAX_SHAKE_INSTANCES);
    // the sustained one stays
    EXPECT_EQ(shaker(cam).runtime->instances.front().presetName, "drunk");
}

// ---- 10. transform mode

TEST_F(Shake, TransformModeShakesAnAnchoredImageAdditively){
    Entity image = scene.createEntity();
    Transform transform;
    transform.position = Vector3(100, 50, 0);
    scene.addComponent<Transform>(image, transform);
    scene.addComponent<UIComponent>(image, {});
    scene.addComponent<ImageComponent>(image, {});
    RectTransformComponent layout;
    layout.usingAnchors = true;
    layout.positionOffset = Vector2(10, 20);
    scene.addComponent<RectTransformComponent>(image, layout);
    scene.addComponent<CameraShakerComponent>(image, {});

    CameraShaker shakerObject(&scene, image);
    // a fixed seed and a clock off the lattice's half points (Perlin is exactly 0.5 on some of them)
    ShakeOptions options;
    options.hasSeed = true;
    options.seed = 37;
    ShakeInstanceHandle handle = shakerObject.shake(ShakeSource(cameraShakePreset(ShakeType::Sustained, 1.0f, 13.0f, 0.0f, 0.2f,
                                                                       Vector3(1, 1, 0), Vector3(0, 0, 40))), options);
    bool rolled = false;
    for (int i = 0; i < 6; i++){
        step();
        rolled = rolled || scene.getComponent<Transform>(image).rotation != Quaternion();
    }
    RectTransformComponent& live = scene.getComponent<RectTransformComponent>(image);
    EXPECT_NE(live.positionOffset, Vector2(10, 20));
    // the layout places it from the offset: the Transform position is the layout's to write
    EXPECT_EQ(scene.getComponent<Transform>(image).position, Vector3(100, 50, 0));
    EXPECT_TRUE(rolled) << "the roll reaches the Transform's rotation";

    // a script writes the offset during the shake: it is the new base
    live.positionOffset = Vector2(300, 400);
    step();
    const ShakerRuntime& runtime = *shaker(image).runtime;
    EXPECT_EQ(runtime.baseAnchorOffset, Vector2(300, 400));
    EXPECT_NE(live.positionOffset, Vector2(300, 400));

    handle.stop(0.0f);
    step(SHAKE_DT, 3);
    EXPECT_EQ(live.positionOffset, Vector2(300, 400));
    EXPECT_EQ(scene.getComponent<Transform>(image).rotation, Quaternion());
}

// S107 D1a T8: a Text Mesh is a renderer in the world, not a flat UI element: its shake moves it
// along z too (3D), in world units; a UI element on the same preset stays in its plane
TEST_F(Shake, TransformModeShakesATextMeshInDepth){
    auto shakeDepth = [this](bool textMesh){
        Entity entity = scene.createEntity();
        scene.addComponent<Transform>(entity, {});
        scene.addComponent<UIComponent>(entity, {});
        scene.addComponent<TextComponent>(entity, {});
        if (textMesh)
            scene.addComponent<TextMeshComponent>(entity, {});
        scene.addComponent<CameraShakerComponent>(entity, {});
        ShakeOptions options;
        options.hasSeed = true;
        options.seed = 37;
        CameraShaker(&scene, entity).shake(ShakeSource(cameraShakePreset(ShakeType::Sustained, 1.0f, 13.0f, 0.0f, 0.2f,
                                                                         Vector3(1, 1, 1), Vector3(0, 0, 0))), options);
        float depth = 0.0f;
        for (int i = 0; i < 60; i++){
            step();
            depth = std::max(depth, std::fabs(shaker(entity).runtime->offsetPosition.z));
        }
        scene.destroyEntity(entity);
        return depth;
    };
    EXPECT_GT(shakeDepth(true), 0.01f) << "a Text Mesh shakes in 3D";
    EXPECT_EQ(shakeDepth(false), 0.0f) << "a UI element shakes flat";
}

TEST_F(Shake, TransformModeRestoresAPlainTransformExactly){
    Entity prop = scene.createEntity();
    Transform transform;
    transform.position = Vector3(1.25f, -3.5f, 7.0f);
    transform.rotation = Quaternion(0.9f, 0.1f, 0.3f, 0.2f).normalized();
    scene.addComponent<Transform>(prop, transform);
    scene.addComponent<CameraShakerComponent>(prop, {});
    const Vector3 cameraShakePosition = transform.position;
    const Quaternion rotation = scene.getComponent<Transform>(prop).rotation;
    ShakeInstanceHandle handle = CameraShaker(&scene, prop).shake(ShakeSource("bump"));
    bool moved = false;
    for (int i = 0; i < 6; i++){
        step();
        moved = moved || scene.getComponent<Transform>(prop).position != cameraShakePosition;
    }
    EXPECT_TRUE(moved);
    while (handle.isValid()) step();
    step();
    EXPECT_EQ(scene.getComponent<Transform>(prop).position, cameraShakePosition);
    EXPECT_EQ(scene.getComponent<Transform>(prop).rotation, rotation);
}

TEST_F(Shake, RemovingTheShakerClearsItsOffset){
    Entity cam = camera();
    CameraShaker(&scene, cam).shake(ShakeSource("drunk"));
    step(SHAKE_DT, 3);
    EXPECT_TRUE(cameraOf(cam).hasViewOffset);
    scene.removeComponent<CameraShakerComponent>(cam);
    EXPECT_FALSE(cameraOf(cam).hasViewOffset);
}

// ---- the edit-mode preview

TEST_F(Shake, EditModePreviewUsesItsOwnRuntime){
    Entity cam = camera();
    system().setPaused(true);
    // A kick starts at full strength even when the editor clock is stopped.
    ASSERT_TRUE(system().previewShake(cam, cameraShakePreset(ShakeType::Kick, 1.0f, 0.0f, 0.0f, 1.0f), "kick"));
    system().update(SHAKE_DT);
    ASSERT_TRUE(cameraOf(cam).hasViewOffset);
    EXPECT_FALSE(shaker(cam).runtime && !shaker(cam).runtime->instances.empty());
    EXPECT_TRUE(system().isPreviewing());
    system().stopPreview();
    EXPECT_FALSE(cameraOf(cam).hasViewOffset);
    EXPECT_FALSE(system().isPreviewing());
    // play clears it too
    ASSERT_TRUE(system().previewAddTrauma(cam, 1.0f));
    system().setPaused(false);
    EXPECT_FALSE(system().isPreviewing());
}

// ---- .shake files and the pool

TEST(ShakeFile, RoundTripsCanonicallyAndKeepsUnknownKeys){
    const std::string text = "{\"format\": \"jasperengine.shake\", \"version\": 1, \"type\": \"sustained\", \"strength\": 0.25,"
                             " \"roughness\": 3, \"fade_in\": 1, \"fade_out\": 1, \"position_influence\": [0.1, 1, 0.1],"
                             " \"rotation_influence\": [20, 1, 1], \"note\": {\"by\": \"designer\"}}";
    ShakeParseResult parsed = parseShakePreset(text);
    ASSERT_TRUE(parsed.ok()) << parsed.errorText();
    EXPECT_EQ(parsed.file->preset, *findBuiltinShakePreset("offroad"));
    const std::string canonical = writeShakePreset(*parsed.file);
    EXPECT_NE(canonical.find("\"note\": {\"by\":\"designer\"}"), std::string::npos);
    ShakeParseResult again = parseShakePreset(canonical);
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(writeShakePreset(*again.file), canonical);
}

TEST(ShakeFile, LenientValuesAndHardErrors){
    ShakeParseResult repaired = parseShakePreset("{\"format\": \"jasperengine.shake\", \"version\": 1, \"strength\": -2,"
                                                 " \"type\": \"wobbly\", \"position_influence\": [1, 2]}");
    ASSERT_TRUE(repaired.ok());
    EXPECT_FLOAT_EQ(repaired.file->preset.strength, 0.0f);
    EXPECT_EQ(repaired.file->preset.type, ShakeType::OneShot);
    EXPECT_EQ(repaired.file->preset.positionInfluence, Vector3(1, 1, 1));
    EXPECT_EQ(repaired.warnings.size(), 3u);

    ShakeParseResult syntax = parseShakePreset("{\n  \"format\": \"jasperengine.shake\",\n  \"version\": 1,\n  \"strength\" 2\n}");
    EXPECT_FALSE(syntax.ok());
    EXPECT_EQ(syntax.line, 4);
    EXPECT_FALSE(parseShakePreset("{\"format\": \"jasperengine.anim\", \"version\": 1}").ok());
    EXPECT_FALSE(parseShakePreset("{\"format\": \"jasperengine.shake\", \"version\": 2}").ok());
    EXPECT_FALSE(parseShakePreset("[1, 2]").ok());
}

TEST(ShakeFile, BuiltinsMatchTheGamesMilkShakeAssets){
    // MilkShake's 13, EZ Camera Shake's 3 and S48's pixel-art pixel_hit, pixel_heavy, pixel_rumble
    EXPECT_EQ(builtinShakePresets().size(), 19u);
    const ShakePreset* punch = findBuiltinShakePreset("punch");
    ASSERT_TRUE(punch);
    EXPECT_EQ(*punch, cameraShakePreset(ShakeType::OneShot, 0.5f, 2.5f, 0.05f, 1.0f, Vector3(4, 0, 0), Vector3(20, 90, 20)));
    const ShakePreset* entity = findBuiltinShakePreset("entity_shake");
    ASSERT_TRUE(entity);
    EXPECT_EQ(*entity, cameraShakePreset(ShakeType::OneShot, 0.2f, 15.0f, 7.0f, 2.0f, Vector3(0, 0, 0), Vector3(20, 0, 20)));
    EXPECT_EQ(findBuiltinShakePreset("explosion.shake"), nullptr);
}

TEST_F(Shake, ShakeFilesPlayAndReloadWhenEdited){
    cameratest::AssetRoot assets;   // asset paths under the test's temporary root
    Entity cam = camera();
    ShakePresetPool::clear();
    ShakePreset p = cameraShakePreset(ShakeType::Sustained, 0.3f, 4.0f, 0.0f, 0.0f);
    cameratest::writeAsset("shakes/boom.shake", writeShakePreset(p));
    ShakeInstanceHandle handle = CameraShake::shake(ShakeSource("shakes/boom.shake"));
    ASSERT_TRUE(handle.isValid());
    EXPECT_FLOAT_EQ(shaker(cam).runtime->instances.back().instance.getPreset().strength, 0.3f);
    // edited on disk (another size): the next shake reads it again
    p.strength = 0.75f;
    p.roughness = 12.5f;
    cameratest::writeAsset("shakes/boom.shake", writeShakePreset(p));
    CameraShake::shake(ShakeSource("shakes/boom.shake"));
    EXPECT_FLOAT_EQ(shaker(cam).runtime->instances.back().instance.getPreset().strength, 0.75f);
    EXPECT_FLOAT_EQ(shaker(cam).runtime->instances.back().instance.getPreset().roughness, 12.5f);
}

// ---- Lua

TEST_F(Shake, LuaApi){
    Entity cam = camera();
    scene.setEntityName(cam, "LuaCam");
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_TRUE(L != nullptr);
    ASSERT_EQ(luaL_dostring(L,
        "local names = CameraShake.getPresetNames()\n"
        "shakeResult = {}\n"
        "shakeResult.names = #names\n"
        "local inst = CameraShake.shake('explosion', {strength = 0.5, seed = 3})\n"
        "shakeResult.valid = inst:isValid()\n"
        "shakeResult.scale = inst.strengthScale\n"
        "shakeResult.state = inst.state\n"
        "inst.roughnessScale = 2\n"
        "shakeResult.rough = inst.roughnessScale\n"
        "local t = CameraShake.shake({type = 'sustained', strength = 1, roughness = 5, rotationInfluence = Vector3(0, 0, 9)})\n"
        "shakeResult.tableValid = t:isValid()\n"
        "t:stop(0)\n"
        "local e = CameraShake.shake({fadeOut = 1, envelope = AnimationCurve.linear(0, 1, 1, 0)})\n"
        "shakeResult.envelopeValid = e:isValid()\n"
        "e:stop(0)\n"
        "shakeResult.badEnvelope = not pcall(CameraShake.shake, {envelope = 3})\n"
        "CameraShake.addTrauma(0.25)\n"
        "shakeResult.badPreset = not pcall(CameraShake.shake, 42)\n"
        "shakeResult.badOption = not pcall(CameraShake.shake, 'explosion', {seed = 'x'})\n"), LUA_OK) << lua_tostring(L, -1);
    auto field = [&](const char* name){
        lua_getglobal(L, "shakeResult");
        lua_getfield(L, -1, name);
        lua_remove(L, -2);
    };
    // (16 before S48's pixel_hit, pixel_heavy and pixel_rumble)
    field("names"); EXPECT_EQ(lua_tointeger(L, -1), 19); lua_pop(L, 1);
    field("valid"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    field("scale"); EXPECT_FLOAT_EQ((float)lua_tonumber(L, -1), 0.5f); lua_pop(L, 1);
    field("state"); EXPECT_STREQ(lua_tostring(L, -1), "fading_in"); lua_pop(L, 1);
    field("rough"); EXPECT_FLOAT_EQ((float)lua_tonumber(L, -1), 2.0f); lua_pop(L, 1);
    field("tableValid"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    field("badPreset"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    field("badOption"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    field("envelopeValid"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    field("badEnvelope"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    EXPECT_EQ(shaker(cam).runtime->instances.size(), 3u);
    EXPECT_FLOAT_EQ(shaker(cam).runtime->trauma.trauma, 0.25f);
    EXPECT_EQ(shaker(cam).runtime->instances[1].instance.getPreset().rotationInfluence, Vector3(0, 0, 9));
    // the table's envelope reaches the instance (VFX R34)
    EXPECT_EQ(shaker(cam).runtime->instances.back().instance.getPreset().envelope, Curve::linear(0.0f, 1.0f, 1.0f, 0.0f));

    // the per-shaker object and its properties
    lua_pushinteger(L, (lua_Integer)cam);
    lua_setglobal(L, "shakeEntity");
    const Entity followed = scene.createEntity();
    scene.addComponent<Transform>(followed, {});
    lua_pushinteger(L, (lua_Integer)followed);
    lua_setglobal(L, "shakeTarget");
    ASSERT_EQ(luaL_dostring(L,
        "local go = GameObject(Engine.scene, shakeEntity)\n"
        "local s = go:getCameraShaker()\n"
        "shakeResult.has = go:hasCameraShaker() and s ~= nil\n"
        "s.mode = '2d'\n"
        "s.traumaPower = 9\n"
        "shakeResult.mode = s.mode\n"
        "shakeResult.power = s.traumaPower\n"
        "local h = s:shakeAt(Vector3(0, 0, 10), 4, 'punch')\n"
        "shakeResult.near = h:isValid()\n"
        "shakeResult.count = s:getInstanceCount()\n"
        "shakeResult.follow = go:getCameraFollow() == nil\n"
        "local f = CameraFollow(Engine.scene, shakeEntity)\n"
        "f.target = GameObject(Engine.scene, shakeTarget)\n"
        "shakeResult.targetOk = f.target ~= nil and f.target.entity == shakeTarget\n"
        "f.offsetSpace = 'target_yaw'\n"
        "shakeResult.space = f.offsetSpace\n"
        "f.target = nil\n"
        "shakeResult.targetNil = f.target == nil\n"), LUA_OK) << lua_tostring(L, -1);
    field("has"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    field("mode"); EXPECT_STREQ(lua_tostring(L, -1), "2d"); lua_pop(L, 1);
    field("power"); EXPECT_FLOAT_EQ((float)lua_tonumber(L, -1), 4.0f); lua_pop(L, 1);
    field("near"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    field("count"); EXPECT_EQ(lua_tointeger(L, -1), 4); lua_pop(L, 1);
    field("follow"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    field("targetOk"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    field("space"); EXPECT_STREQ(lua_tostring(L, -1), "target_yaw"); lua_pop(L, 1);
    field("targetNil"); EXPECT_TRUE(lua_toboolean(L, -1)); lua_pop(L, 1);
    EXPECT_EQ(scene.getComponent<CameraFollowComponent>(cam).target, NULL_ENTITY);
}

// ---- review fixes

TEST_F(Shake, TransformModeLeavesRelativeScriptMovesExact){
    // a script moving the GameObject relative to its current pose (position = position + v * dt)
    // sees the unshaken pose each frame (preUpdate writes the base back): no shake soaks in
    Entity prop = scene.createEntity();
    Transform transform;
    transform.position = Vector3(2, 1, 0);
    scene.addComponent<Transform>(prop, transform);
    scene.addComponent<CameraShakerComponent>(prop, {});
    ShakeOptions options;
    options.hasSeed = true;
    options.seed = 11;
    ShakeInstanceHandle handle = CameraShaker(&scene, prop).shake(ShakeSource(cameraShakePreset(ShakeType::OneShot, 1.0f, 13.0f, 0.05f, 0.3f,
                                                                                    Vector3(1, 1, 1), Vector3(5, 5, 5))), options);
    const Vector3 velocity(0.5f, 0.0f, -0.25f);
    int frames = 0;
    bool moved = false;
    while ((handle.isValid() || shaker(prop).runtime->transformActive) && frames < 300){
        system().preUpdate();
        Transform& t = scene.getComponent<Transform>(prop);
        t.position = t.position + velocity * SHAKE_DT;   // the script
        step();
        frames++;
        moved = moved || scene.getComponent<Transform>(prop).position != Vector3(2, 1, 0) + velocity * (SHAKE_DT * frames);
    }
    EXPECT_TRUE(moved) << "the shake showed while the script moved it";
    const Vector3 expected = Vector3(2, 1, 0) + velocity * (SHAKE_DT * frames);
    const Vector3 got = scene.getComponent<Transform>(prop).position;
    EXPECT_NEAR(got.x, expected.x, 1e-4f);
    EXPECT_NEAR(got.y, expected.y, 1e-4f);
    EXPECT_NEAR(got.z, expected.z, 1e-4f);
    EXPECT_EQ(scene.getComponent<Transform>(prop).rotation, Quaternion());
}

TEST_F(Shake, TwoDTransformModeUsesTheSceneCameraHeight){
    Entity cam = camera(Vector3(0, 0, 0), CameraType::CAMERA_ORTHO);
    // setCamera sizes an auto-resized camera to the canvas: a fixed 20-unit view after it
    scene.setCamera(cam);
    cameraOf(cam).autoResize = false;
    cameraOf(cam).bottomClip = 0.0f;
    cameraOf(cam).topClip = 20.0f;
    Entity sprite = scene.createEntity();
    scene.addComponent<Transform>(sprite, {});
    CameraShakerComponent component;
    component.mode = CameraShakeMode::Mode2D;
    scene.addComponent<CameraShakerComponent>(sprite, component);
    CameraShaker(&scene, sprite).shake(ShakeSource(cameraShakePreset(ShakeType::Sustained, 1.0f, 13.0f, 0.0f, 0.0f)));
    float maxX = 0.0f;
    for (int i = 0; i < 300; i++){
        step();
        maxX = std::max(maxX, std::fabs(shaker(sprite).runtime->offsetPosition.x));
    }
    // tenths of the camera's 20 units, not of the canvas
    EXPECT_LE(maxX, 2.0f);
    EXPECT_GT(maxX, 0.2f);
}

TEST_F(Shake, TheAudioListenerKeepsTheSteadyUp){
    Entity cam = camera(Vector3(0, 0, 10));
    cameraOf(cam).hasViewOffset = true;
    cameraOf(cam).viewOffsetRotation = shakeEulerToQuaternion(Vector3(0, 0, 30));
    render(cam);
    const Vector3 steady = cameraOf(cam).steadyWorldUp;
    EXPECT_NEAR(steady.x, 0.0f, 1e-5f);
    EXPECT_NEAR(steady.y, 1.0f, 1e-5f);
    // the drawn view rolled
    EXPECT_GT(std::fabs(cameraOf(cam).worldUp.x), 0.1f);
}

TEST_F(Shake, RemovingOrAddingTheCameraSwitchesModeCleanly){
    Entity cam = camera(Vector3(1, 2, 3));
    CameraShaker(&scene, cam).shake(ShakeSource(cameraShakePreset(ShakeType::Sustained, 1.0f, 13.0f, 0.0f, 0.0f)));
    step(SHAKE_DT, 4);
    ASSERT_TRUE(cameraOf(cam).hasViewOffset);
    scene.removeComponent<CameraComponent>(cam);
    EXPECT_FALSE(shaker(cam).runtime->applied);
    EXPECT_EQ(shaker(cam).runtime->offsetPosition, Vector3(0, 0, 0));
    // transform mode from its own pose
    step(SHAKE_DT, 4);
    EXPECT_TRUE(shaker(cam).runtime->transformActive);
    EXPECT_NE(scene.getComponent<Transform>(cam).position, Vector3(1, 2, 3));
    // a camera again: the Transform gets its base back at once, the shake goes to the view
    CameraComponent component;
    component.useTarget = false;
    scene.addComponent<CameraComponent>(cam, component);
    EXPECT_EQ(scene.getComponent<Transform>(cam).position, Vector3(1, 2, 3));
    EXPECT_FALSE(shaker(cam).runtime->transformActive);
    step(SHAKE_DT, 3);
    EXPECT_TRUE(cameraOf(cam).hasViewOffset);
    EXPECT_EQ(scene.getComponent<Transform>(cam).position, Vector3(1, 2, 3));
}

TEST_F(Shake, StaticCallsInAPausedSceneAreDroppedWithTheirOwnWarning){
    camera();
    system().setPaused(true);
    cameratest::takeWarnings();
    EXPECT_FALSE(CameraShake::shake(ShakeSource("explosion")).isValid());
    std::vector<std::string> warnings = cameratest::takeWarnings();
    for (const std::string& warning : warnings){
        EXPECT_EQ(warning.find("no global Camera Shaker"), std::string::npos) << "a pause is not a missing shaker: " << warning;
    }
    system().setPaused(false);
    EXPECT_TRUE(CameraShake::shake(ShakeSource("explosion")).isValid());
}

// #586, owner decision 2026-12-08: a call that reaches no global shaker warns each time, naming
// itself and what to add (it warned once per Play, so a later call looked like it worked)
TEST_F(Shake, EveryCallWithNoGlobalShakerWarnsAndNamesItself){
    cameratest::takeWarnings();
    for (int i = 0; i < 3; i++) EXPECT_FALSE(CameraShake::shake(ShakeSource("explosion")).isValid());
    EXPECT_FALSE(CameraShake::shakeAt(Vector3(0, 0, 0), 10.0f, ShakeSource("explosion")).isValid());
    EXPECT_FALSE(CameraShake::kick(3.0f, 0.5f).isValid());
    CameraShake::addTrauma(0.5f);
    CameraShake::stopAll();
    const std::vector<std::string> warnings = cameratest::takeWarnings();
    const std::vector<std::string> calls = {"CameraShake.shake:", "CameraShake.shake:", "CameraShake.shake:",
                                            "CameraShake.shakeAt:", "CameraShake.kick:", "CameraShake.addTrauma:"};
    ASSERT_EQ(warnings.size(), calls.size()) << "one per call that shook nothing; stopAll has nothing to lose";
    for (size_t i = 0; i < calls.size(); i++){
        EXPECT_EQ(warnings[i].rfind(calls[i], 0), 0u) << warnings[i];
        EXPECT_NE(warnings[i].find("no global Camera Shaker (add a Camera Shaker component to the camera that should shake"),
                  std::string::npos) << warnings[i];
    }
    // a shaker with Global off is not reached either; once one is global, nothing warns
    const Entity cam = camera();
    shaker(cam).global = false;
    EXPECT_FALSE(CameraShake::shake(ShakeSource("explosion")).isValid());
    EXPECT_EQ(cameratest::takeWarnings().size(), 1u);
    shaker(cam).global = true;
    EXPECT_TRUE(CameraShake::shake(ShakeSource("explosion")).isValid());
    CameraShake::addTrauma(0.5f);
    EXPECT_TRUE(cameratest::takeWarnings().empty());
}

// ---- 13. the budget

TEST_F(Shake, FourShakersWithEightInstancesStayWithinBudget){
    std::vector<Entity> cams;
    for (int i = 0; i < 4; i++){
        Entity cam = camera();
        cams.push_back(cam);
        CameraShaker object(&scene, cam);
        for (int k = 0; k < 8; k++) object.shake(ShakeSource("drunk"));
        object.addTrauma(1.0f);
        shaker(cam).traumaDecay = 0.0f;
    }
    step(SHAKE_DT, 10);
    std::vector<double> frames;
    for (int batch = 0; batch < 21; batch++){
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 100; i++) step();
        auto end = std::chrono::steady_clock::now();
        frames.push_back(std::chrono::duration<double, std::milli>(end - start).count() / 100.0);
    }
    std::sort(frames.begin(), frames.end());
    const double median = frames[frames.size() / 2];
    RecordProperty("median_ms_per_frame", std::to_string(median));
    std::printf("[bench] camera shake: 4 shakers x 8 instances, median %.4f ms per frame (budget 0.02)\n", median);
#ifdef NDEBUG
    // a wall-clock budget: enforced where perfSlack() asks for it (the benchmark run)
    if (const double slack = testsupport::perfSlack(); slack > 0.0){
        EXPECT_LE(median, 0.02 * slack) << "4 shakers x 8 instances: " << median << " ms per frame";
    }
#endif
    // idle shakers cost nothing (no runtime touched beyond the early-out)
    for (Entity cam : cams) EXPECT_EQ(shaker(cam).runtime->instances.size(), 8u);
}

// ---- 14. VFX R34: the envelope curve

namespace {

    // A .shake as today's writer saves it (VFX AC21): guid, pixel units, a tick and an unknown key
    const char* const kSavedShake =
        "{\n"
        "  \"format\": \"jasperengine.shake\",\n"
        "  \"version\": 1,\n"
        "  \"guid\": \"0123456789abcdef0123456789abcdef\",\n"
        "  \"type\": \"one_shot\",\n"
        "  \"strength\": 0.35,\n"
        "  \"roughness\": 6,\n"
        "  \"fade_in\": 0.1,\n"
        "  \"fade_out\": 0.75,\n"
        "  \"position_influence\": [1, 0.5, 0],\n"
        "  \"rotation_influence\": [0, 0, 2.5],\n"
        "  \"units\": \"pixels\",\n"
        "  \"tick\": 24,\n"
        "  \"note\": \"boss stomp\"\n"
        "}\n";

    const char* const kExplosionShake =
        "{\n"
        "  \"format\": \"jasperengine.shake\",\n"
        "  \"version\": 1,\n"
        "  \"type\": \"one_shot\",\n"
        "  \"strength\": 0.2,\n"
        "  \"roughness\": 15,\n"
        "  \"fade_in\": 0.05,\n"
        "  \"fade_out\": 1,\n"
        "  \"position_influence\": [1, 1, 0],\n"
        "  \"rotation_influence\": [20, 20, 20]\n"
        "}\n";

    struct FrozenShakeSample{
        int step;           // after this many steps of 1/60 s, from 0
        float strength;     // getCurrentStrength(): preset strength x fade
        float noiseTime;    // getNoiseTime(), seed 0
    };

    struct FrozenShake{
        const char* name;   // a built-in, or "saved" (kSavedShake)
        int steps;          // the editor graph's sample count (shakePreviewDuration at 60 Hz)
        std::vector<FrozenShakeSample> samples;
    };

    // The linear fades before the envelope existed, frozen: each preset played as
    // sampleShakePreset plays it (seed 0, 60 Hz, a sustained one stopped at fade_in + 1 s),
    // every 15th step and the last. Values computed in IEEE single precision from the
    // ShakeInstance step of that time; the kicks have no fade and are checked apart.
    const std::vector<FrozenShake>& frozenShakes(){
        static const std::vector<FrozenShake> frozen = {
            {"explosion", 124, {
                {14, 0.160000041f, 2.97500014f}, {29, 0.110000089f, 5.53750181f}, {44, 0.060000062f, 7.16250324f},
                {59, 0.0100000566f, 7.8500042f}, {74, 0.0f, 7.87500429f}, {89, 0.0f, 7.87500429f},
                {104, 0.0f, 7.87500429f}, {119, 0.0f, 7.87500429f}, {123, 0.0f, 7.87500429f}}},
            {"light_explosion", 124, {
                {14, 0.0800000206f, 2.38000059f}, {29, 0.0550000444f, 4.43000174f}, {44, 0.030000031f, 5.7300024f},
                {59, 0.00500002829f, 6.28000355f}, {74, 0.0f, 6.30000401f}, {89, 0.0f, 6.30000401f},
                {104, 0.0f, 6.30000401f}, {119, 0.0f, 6.30000401f}, {123, 0.0f, 6.30000401f}}},
            {"earthquake", 124, {
                {14, 0.0800000206f, 3.03750014f}, {29, 0.0550000444f, 5.60000181f}, {44, 0.030000031f, 7.22500324f},
                {59, 0.00500002829f, 7.9125042f}, {74, 0.0f, 7.93750429f}, {89, 0.0f, 7.93750429f},
                {104, 0.0f, 7.93750429f}, {119, 0.0f, 7.93750429f}, {123, 0.0f, 7.93750429f}}},
            {"punch", 124, {
                {14, 0.400000095f, 0.495833397f}, {29, 0.275000215f, 0.922917008f}, {44, 0.150000155f, 1.19375062f},
                {59, 0.0250001401f, 1.30833411f}, {74, 0.0f, 1.31250083f}, {89, 0.0f, 1.31250083f},
                {104, 0.0f, 1.31250083f}, {119, 0.0f, 1.31250083f}, {123, 0.0f, 1.31250083f}}},
            {"shock", 91, {
                {14, 0.0266666468f, 9.13888741f}, {29, 0.00166664855f, 12.8888817f}, {44, 0.0f, 12.9166594f},
                {59, 0.0f, 12.9166594f}, {74, 0.0f, 12.9166594f}, {89, 0.0f, 12.9166594f},
                {90, 0.0f, 12.9166594f}}},
            {"electrocute", 181, {
                {14, 0.0500000007f, 4.66666651f}, {29, 0.0500000007f, 9.66666603f}, {44, 0.0500000007f, 14.6666613f},
                {59, 0.0500000007f, 19.666666f}, {74, 0.0f, 20.0f}, {89, 0.0f, 20.0f},
                {104, 0.0f, 20.0f}, {119, 0.0f, 20.0f}, {134, 0.0f, 20.0f},
                {149, 0.0f, 20.0f}, {164, 0.0f, 20.0f}, {179, 0.0f, 20.0f},
                {180, 0.0f, 20.0f}}},
            {"drunk", 181, {
                {14, 0.100000001f, 0.0816666782f}, {29, 0.100000001f, 0.169166654f}, {44, 0.100000001f, 0.256666571f},
                {59, 0.100000001f, 0.344166487f}, {74, 0.0f, 0.349999815f}, {89, 0.0f, 0.349999815f},
                {104, 0.0f, 0.349999815f}, {119, 0.0f, 0.349999815f}, {134, 0.0f, 0.349999815f},
                {149, 0.0f, 0.349999815f}, {164, 0.0f, 0.349999815f}, {179, 0.0f, 0.349999815f},
                {180, 0.0f, 0.349999815f}}},
            {"offroad", 181, {
                {14, 0.0625f, 0.087500006f}, {29, 0.125000045f, 0.362500072f}, {44, 0.187499985f, 0.825000346f},
                {59, 0.249999925f, 1.47500026f}, {74, 0.25f, 2.22499967f}, {89, 0.25f, 2.97499895f},
                {104, 0.25f, 3.72499824f}, {119, 0.25f, 4.4749999f}, {134, 0.18750006f, 5.13749981f},
                {149, 0.125000119f, 5.61249971f}, {164, 0.0625000671f, 5.9000001f}, {179, 6.98491931e-08f, 6.00000048f},
                {180, 0.0f, 6.00000048f}}},
            {"jumpscare_2d", 181, {
                {14, 0.200000003f, 3.5f}, {29, 0.200000003f, 7.25f}, {44, 0.200000003f, 11.0f},
                {59, 0.200000003f, 14.75f}, {74, 0.0f, 15.0f}, {89, 0.0f, 15.0f},
                {104, 0.0f, 15.0f}, {119, 0.0f, 15.0f}, {134, 0.0f, 15.0f},
                {149, 0.0f, 15.0f}, {164, 0.0f, 15.0f}, {179, 0.0f, 15.0f},
                {180, 0.0f, 15.0f}}},
            {"eh_shake", 241, {
                {14, 0.100000001f, 0.350000054f}, {29, 0.100000001f, 0.724999845f}, {44, 0.100000001f, 1.09999955f},
                {59, 0.100000001f, 1.47499919f}, {74, 0.0916666463f, 1.83541584f}, {89, 0.0833332911f, 2.16458249f},
                {104, 0.0749999359f, 2.4624989f}, {119, 0.0666665807f, 2.72916555f}, {134, 0.0583332255f, 2.96458173f},
                {149, 0.0499998704f, 3.1687479f}, {164, 0.0416665152f, 3.34166408f}, {179, 0.03333316f, 3.48333025f},
                {194, 0.0249998048f, 3.59374619f}, {209, 0.016666472f, 3.67291212f}, {224, 0.00833313912f, 3.72082806f},
                {239, 0.0f, 3.73749399f}, {240, 0.0f, 3.73749399f}}},
            {"entity_shake", 601, {
                {14, 0.00714285765f, 0.0625f}, {29, 0.0142857153f, 0.258928597f}, {44, 0.021428572f, 0.589285731f},
                {59, 0.0285714306f, 1.05357158f}, {74, 0.0357142873f, 1.65178585f}, {89, 0.042857144f, 2.38392878f},
                {104, 0.0500000007f, 3.25000024f}, {119, 0.0571429022f, 4.25000048f}, {134, 0.0642858073f, 5.38393068f},
                {149, 0.0714287087f, 6.65179014f}, {164, 0.0785716102f, 8.05357933f}, {179, 0.0857145116f, 9.58929729f},
                {194, 0.092857413f, 11.2589455f}, {209, 0.100000314f, 13.0625219f}, {224, 0.107143216f, 15.0000277f},
                {239, 0.114286117f, 17.0714607f}, {254, 0.121429019f, 19.2768269f}, {269, 0.128571913f, 21.6161232f},
                {284, 0.135714814f, 24.0893478f}, {299, 0.142857715f, 26.6965008f}, {314, 0.150000617f, 29.437582f},
                {329, 0.157143518f, 32.3125954f}, {344, 0.16428642f, 35.3215332f}, {359, 0.171429321f, 38.4644089f},
                {374, 0.178572223f, 41.7411995f}, {389, 0.185715124f, 45.1519394f}, {404, 0.192858025f, 48.6965942f},
                {419, 0.200000003f, 52.3751831f}, {434, 0.175000027f, 55.9064331f}, {449, 0.150000051f, 58.9689331f},
                {464, 0.125000075f, 61.5626831f}, {479, 0.100000098f, 63.6876831f}, {494, 0.0750001222f, 65.3439331f},
                {509, 0.0500001423f, 66.5314331f}, {524, 0.0250001233f, 67.2501831f}, {539, 1.23307117e-07f, 67.5001831f},
                {554, 0.0f, 67.5001831f}, {569, 0.0f, 67.5001831f}, {584, 0.0f, 67.5001831f},
                {599, 0.0f, 67.5001831f}, {600, 0.0f, 67.5001831f}}},
            {"invader_drunk", 181, {
                {14, 0.100000001f, 0.116666667f}, {29, 0.100000001f, 0.241666764f}, {44, 0.100000001f, 0.366666645f},
                {59, 0.100000001f, 0.491666526f}, {74, 0.0875000134f, 0.609374881f}, {89, 0.0750000253f, 0.711458266f},
                {104, 0.0625000373f, 0.797916651f}, {119, 0.0500000492f, 0.868749976f}, {134, 0.0375000611f, 0.923958361f},
                {149, 0.0250000712f, 0.963541806f}, {164, 0.0125000617f, 0.98750025f}, {179, 6.16535587e-08f, 0.995833635f},
                {180, 0.0f, 0.995833635f}}},
            {"invaders_explosion", 98, {
                {14, 0.183333278f, 1.9120369f}, {29, 0.058333233f, 2.95370293f}, {44, 0.0f, 3.08333206f},
                {59, 0.0f, 3.08333206f}, {74, 0.0f, 3.08333206f}, {89, 0.0f, 3.08333206f},
                {97, 0.0f, 3.08333206f}}},
            {"handheld", 181, {
                {14, 0.125f, 0.00729166809f}, {29, 0.250000089f, 0.0302083418f}, {44, 0.37499997f, 0.0687500089f},
                {59, 0.499999851f, 0.122916661f}, {74, 0.5f, 0.185416609f}, {89, 0.5f, 0.247916549f},
                {104, 0.5f, 0.31041649f}, {119, 0.5f, 0.37291643f}, {134, 0.375000119f, 0.428124756f},
                {149, 0.250000238f, 0.467708081f}, {164, 0.125000134f, 0.491666436f}, {179, 1.39698386e-07f, 0.499999791f},
                {180, 0.0f, 0.499999791f}}},
            {"vibration", 121, {
                {14, 0.100000001f, 1.16666675f}, {29, 0.200000003f, 4.83333445f}, {44, 0.200000003f, 9.83333397f},
                {59, 0.200000003f, 14.8333292f}, {74, 0.200000003f, 19.8333359f}, {89, 0.200000003f, 24.8333454f},
                {104, 0.099999927f, 28.6666794f}, {119, 0.0f, 30.0000095f}, {120, 0.0f, 30.0000095f}}},
            {"bump", 112, {
                {14, 1.0f, 0.713333368f}, {29, 0.583333373f, 1.35777783f}, {44, 0.166666731f, 1.66888905f},
                {59, 0.0f, 1.70000017f}, {74, 0.0f, 1.70000017f}, {89, 0.0f, 1.70000017f},
                {104, 0.0f, 1.70000017f}, {111, 0.0f, 1.70000017f}}},
            {"pixel_rumble", 73, {
                {14, 1.0f, 1.86666667f}, {29, 1.0f, 3.86666822f}, {44, 1.0f, 5.86666632f},
                {59, 1.0f, 7.86666441f}, {72, 0.0f, 8.73333168f}}},
            {"saved", 112, {
                {14, 0.280000001f, 1.07000005f}, {29, 0.163333341f, 2.03666687f}, {44, 0.0466666855f, 2.50333357f},
                {59, 0.0f, 2.55000019f}, {74, 0.0f, 2.55000019f}, {89, 0.0f, 2.55000019f},
                {104, 0.0f, 2.55000019f}, {111, 0.0f, 2.55000019f}}},
        };
        return frozen;
    }

    // sampleShakePreset's loop, stepping only: the instance after `steps` steps
    template<typename F>
    void playFrozen(const ShakePreset& preset, int steps, F&& atStep){
        ShakeInstance instance(preset, 0);
        const float stopAt = preset.fadeIn + 1.0f;
        bool stopped = false;
        for (int i = 0; i < steps; i++){
            if (!stopped && preset.type == ShakeType::Sustained && (float)i * SHAKE_DT >= stopAt){
                instance.stop();
                stopped = true;
            }
            instance.step(SHAKE_DT);
            atStep(i, instance);
        }
    }

}

TEST(ShakeEnvelope, PresetsWithoutOneShakeAsBefore){
    ShakeParseResult saved = parseShakePreset(kSavedShake);
    ASSERT_TRUE(saved.ok()) << saved.errorText();
    size_t checked = 0;
    for (const FrozenShake& frozen : frozenShakes()){
        const ShakePreset* builtin = findBuiltinShakePreset(frozen.name);
        const ShakePreset preset = builtin ? *builtin : saved.file->preset;
        ASSERT_TRUE(builtin || std::string(frozen.name) == "saved") << frozen.name;
        EXPECT_TRUE(preset.envelope.empty()) << frozen.name;
        size_t next = 0;
        playFrozen(preset, frozen.steps, [&](int step, const ShakeInstance& instance){
            if (next >= frozen.samples.size() || frozen.samples[next].step != step) return;
            const FrozenShakeSample& sample = frozen.samples[next++];
            EXPECT_NEAR(instance.getCurrentStrength(), sample.strength, 1e-6f + 1e-5f * sample.strength)
                << frozen.name << " step " << step;
            EXPECT_NEAR(instance.getNoiseTime(), sample.noiseTime, 1e-4f * std::max(1.0f, sample.noiseTime))
                << frozen.name << " step " << step;
        });
        EXPECT_EQ(next, frozen.samples.size()) << frozen.name;
        checked++;
    }
    // every built-in but the two kicks, and the saved file
    EXPECT_EQ(checked, builtinShakePresets().size() - 2u + 1u);

    // a kick has no fade to replace: an envelope leaves its jolt as it is
    for (const char* name : {"pixel_hit", "pixel_heavy"}){
        const ShakePreset* kick = findBuiltinShakePreset(name);
        ASSERT_TRUE(kick);
        ShakePreset shaped = *kick;
        shaped.envelope = Curve::constant(0.25f);
        ShakeInstance plain(*kick, 0), withEnvelope(shaped, 0);
        for (int i = 0; i < 30; i++){
            const ShakeOffset a = plain.update(SHAKE_DT);
            const ShakeOffset b = withEnvelope.update(SHAKE_DT);
            EXPECT_EQ(a.pixels, b.pixels) << name << " step " << i;
            EXPECT_EQ(plain.isFinished(), withEnvelope.isFinished()) << name << " step " << i;
        }
        EXPECT_FLOAT_EQ(ShakeInstance(*kick, 0).getCurrentStrength(), kick->strength);
    }
}

TEST(ShakeEnvelope, FilesWithoutOneWriteTheSameText){
    ShakeParseResult saved = parseShakePreset(kSavedShake);
    ASSERT_TRUE(saved.ok()) << saved.errorText();
    EXPECT_EQ(writeShakePreset(*saved.file), kSavedShake);
    const ShakePreset* explosion = findBuiltinShakePreset("explosion");
    ASSERT_TRUE(explosion);
    EXPECT_EQ(writeShakePreset(*explosion), kExplosionShake);
    for (const BuiltinShakePreset& builtin : builtinShakePresets()){
        const std::string text = writeShakePreset(builtin.preset);
        EXPECT_EQ(text.find("envelope"), std::string::npos) << builtin.name;
        ShakeParseResult again = parseShakePreset(text);
        ASSERT_TRUE(again.ok()) << builtin.name << ": " << again.errorText();
        EXPECT_TRUE(again.warnings.empty()) << builtin.name;
        EXPECT_EQ(again.file->preset, builtin.preset) << builtin.name;
        EXPECT_EQ(writeShakePreset(*again.file), text) << builtin.name;
    }
}

TEST(ShakeEnvelope, TheCurveShapesTheAmplitudeOverTheLife){
    // up over the first quarter, down over the rest, on a 1 s shake of amplitude 0.5
    const Curve envelope = Curve::polyline({{0.0f, 0.0f}, {0.25f, 1.0f}, {1.0f, 0.0f}});
    const ShakePreset preset = makeEnvelopeShakePreset(0.5f, 10.0f, 1.0f, envelope);
    EXPECT_EQ(preset.type, ShakeType::OneShot);
    EXPECT_FLOAT_EQ(preset.fadeOut, 1.0f);
    EXPECT_EQ(preset.rotationInfluence, Vector3(0, 0, 0));
    ShakeInstance instance(preset, 0);
    EXPECT_FLOAT_EQ(instance.getCurrentStrength(), 0.0f) << "envelope(0)";
    // the first step only leaves the (instant) fade in: the life starts with the fade out
    instance.step(SHAKE_DT);
    EXPECT_FLOAT_EQ(instance.getLife(), 0.0f);
    // the noise keeps its speed under an envelope (a fade of 0 would have held it)
    EXPECT_NEAR(instance.getNoiseTime(), 10.0f * SHAKE_DT, 1e-6f);
    struct Expected{ int steps; float life; float amplitude; };
    const Expected expected[] = {
        {7, 7.0f / 60.0f, 0.5f * (7.0f / 60.0f) / 0.25f},
        {15, 0.25f, 0.5f},
        {30, 0.5f, 0.5f * (1.0f - 0.25f / 0.75f)},
        {45, 0.75f, 0.5f * (1.0f - 0.5f / 0.75f)},
    };
    int done = 0;
    for (const Expected& e : expected){
        for (; done < e.steps; done++) instance.step(SHAKE_DT);
        EXPECT_NEAR(instance.getLife(), e.life, 1e-4f) << e.steps << " steps";
        EXPECT_NEAR(instance.getCurrentStrength(), e.amplitude, 1e-4f) << e.steps << " steps";
        const ShakeOffset offset = instance.getOffset();
        const ShakeOffset reference = evaluateShake(preset, 0, instance.getNoiseTime(), instance.getCurrentStrength());
        EXPECT_EQ(offset.position, reference.position);
        EXPECT_FLOAT_EQ(offset.position.z, 0.0f) << "x and y only";
    }
    for (int i = 0; i < 20 && !instance.isFinished(); i++) instance.step(SHAKE_DT);
    EXPECT_TRUE(instance.isFinished());
    EXPECT_FLOAT_EQ(instance.getCurrentStrength(), 0.0f);

    // a sustained shake: the life holds at the end of the fade in until stopped
    ShakePreset sustained = cameraShakePreset(ShakeType::Sustained, 1.0f, 1.0f, 1.0f, 1.0f);
    sustained.envelope = Curve::polyline({{0.0f, 0.0f}, {0.5f, 2.0f}, {1.0f, 0.0f}});
    ShakeInstance held(sustained, 0);
    for (int i = 0; i < 30; i++) held.step(SHAKE_DT);
    EXPECT_NEAR(held.getLife(), 0.25f, 1e-4f);
    EXPECT_NEAR(held.getCurrentStrength(), 1.0f, 1e-4f);
    for (int i = 0; i < 100; i++) held.step(SHAKE_DT);
    EXPECT_EQ(held.getState(), ShakeState::Sustained);
    EXPECT_FLOAT_EQ(held.getLife(), 0.5f);
    EXPECT_FLOAT_EQ(held.getCurrentStrength(), 2.0f) << "an envelope may go above 1";
    held.stop();
    for (int i = 0; i < 30; i++) held.step(SHAKE_DT);
    EXPECT_NEAR(held.getLife(), 0.75f, 1e-4f);
    EXPECT_NEAR(held.getCurrentStrength(), 1.0f, 1e-4f);
}

TEST(ShakeEnvelope, TheFileKeepsItAndDropsABadOne){
    ShakePreset preset = cameraShakePreset(ShakeType::OneShot, 0.4f, 8.0f, 0.1f, 0.5f);
    preset.envelope = Curve::polyline({{0.0f, 1.0f}, {0.3f, 0.2f}, {1.0f, 0.0f}});
    const std::string text = writeShakePreset(preset);
    EXPECT_NE(text.find("\n  \"envelope\": [["), std::string::npos) << text;
    ShakeParseResult parsed = parseShakePreset(text);
    ASSERT_TRUE(parsed.ok()) << parsed.errorText();
    EXPECT_TRUE(parsed.warnings.empty());
    EXPECT_EQ(parsed.file->preset, preset);
    EXPECT_EQ(writeShakePreset(*parsed.file), text);

    ShakeParseResult bad = parseShakePreset("{\"format\": \"jasperengine.shake\", \"version\": 1, \"envelope\": \"loud\"}");
    ASSERT_TRUE(bad.ok()) << bad.errorText();
    EXPECT_TRUE(bad.file->preset.envelope.empty());
    ASSERT_EQ(bad.warnings.size(), 1u);
    EXPECT_EQ(bad.warnings[0].rfind("envelope", 0), 0u) << bad.warnings[0];
}

TEST_F(Shake, ACodeShakeFallsOffWithDistanceAndStopsByHandle){
    Entity nearCam = camera(Vector3(0, 0, 0));
    Entity farCam = camera(Vector3(100, 0, 0));
    const ShakePreset preset = makeEnvelopeShakePreset(0.5f, 10.0f, 1.0f, Curve::polyline({{0.0f, 1.0f}, {1.0f, 0.0f}}));
    ShakeOptions options;
    options.unscaled = 1;
    ShakeInstanceHandle handle = CameraShake::shakeAt(Vector3(5, 0, 0), 10.0f, ShakeSource(preset), options);
    ASSERT_TRUE(handle.isValid());
    EXPECT_EQ(handle.getCount(), 1) << "the far camera is out of the radius";
    EXPECT_NEAR(handle.getStrengthScale(), 0.5f, 1e-6f);
    ASSERT_TRUE(shaker(nearCam).runtime);
    EXPECT_TRUE(!shaker(farCam).runtime || shaker(farCam).runtime->instances.empty());
    EXPECT_EQ(shaker(nearCam).runtime->instances.back().instance.getPreset().envelope, preset.envelope);

    // on unscaled time: a frozen game (scaled delta 0) still runs it
    step(0.0f, 2, SHAKE_DT);
    {
        const ShakeInstance& instance = shaker(nearCam).runtime->instances.back().instance;
        EXPECT_NEAR(instance.getLife(), SHAKE_DT, 1e-6f);
        // amplitude x envelope(life) x the distance scale
        EXPECT_NEAR(instance.getCurrentStrength(), 0.5f * (1.0f - SHAKE_DT) * 0.5f, 1e-5f);
    }

    // with no radius: every global shaker
    ShakeInstanceHandle everywhere = CameraShake::shake(ShakeSource(preset));
    EXPECT_EQ(everywhere.getCount(), 2);

    handle.stop(0.0f);
    step();
    EXPECT_FALSE(handle.isValid());
    EXPECT_TRUE(everywhere.isValid());
    everywhere.stop(0.0f);
    step();
    EXPECT_FALSE(everywhere.isValid());
    EXPECT_TRUE(shaker(nearCam).runtime->instances.empty());
}

}  // namespace CameraShakeTest_cpp
