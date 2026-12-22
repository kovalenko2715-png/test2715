// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The determinism harness: the same scene and the same inputs give the same simulation, step for
// step and bit for bit, through the engine's own frame (Engine::systemUpdate: the fixed steps, the
// scripts, the physics and its interpolation). A 3D scene (Jolt: a pile of boxes and convex hulls,
// a kinematic lift, a pushed body) and a 2D one (Box2D: a ramp, circles and boxes, a lift, a
// pushed ball). The inputs come from onFixedUpdate, so they are the same per step however the steps
// fall in frames. Each run hashes every body's pose and velocity after every frame.
// - the same run twice in fresh scenes;
// - one step per frame against several (a frame delta of N steps): equal after the same steps;
// - a scene whose worlds already ran the level (its GameObjects put back, their scripts made again
//   and the worlds restarted, as the editor's Play does) against fresh worlds: Box2D and Jolt repeat a run
//   only from the same history, so without PhysicsSystem::restartWorlds the level leaves the
//   fresh run at its first frame (#44, #463).

#include "ScriptTestHarness.h"

#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "object/physics/Rigidbody.h"
#include "object/physics/Rigidbody2D.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace SimulationDeterminismTest_cpp {

using namespace jasperengine;
using namespace jasperengine::scripttest;

namespace {

    // a power of two: N steps a frame are exactly N fixed steps, no rounding left over
    constexpr double STEP = 1.0 / 64.0;

    // inputs per fixed step: a force pattern and an impulse on a dynamic body, a lift moved by
    // MovePosition, all counted in steps
    const char* PUSHER_3D =
        "local M = {}\n"
        "function M:init() self.rb = Rigidbody(self.scene, self.entity); self.n = 0; RegisterEngineEvent(self, 'onFixedUpdate') end\n"
        "function M:onFixedUpdate()\n"
        "  self.n = self.n + 1\n"
        "  if self.n % 37 < 9 then self.rb:applyForce(Vector3(1500 * math.sin(self.n * 0.1), 0, 900)) end\n"
        "  if self.n == 50 then self.rb:applyImpulse(Vector3(0, 2500, -400)) end\n"
        "end\n"
        "return M\n";
    const char* LIFT_3D =
        "local M = {}\n"
        "function M:init() self.rb = Rigidbody(self.scene, self.entity); self.n = 0; self.base = GameObject(self.scene, self.entity).position; RegisterEngineEvent(self, 'onFixedUpdate') end\n"
        "function M:onFixedUpdate()\n"
        "  self.n = self.n + 1\n"
        "  self.rb:movePosition(Vector3(self.base.x + 2 * math.sin(self.n * 0.03), self.base.y + 0.5 * math.sin(self.n * 0.05), self.base.z))\n"
        "end\n"
        "return M\n";
    const char* PUSHER_2D =
        "local M = {}\n"
        "function M:init() self.rb = Rigidbody2D(self.scene, self.entity); self.n = 0; RegisterEngineEvent(self, 'onFixedUpdate') end\n"
        "function M:onFixedUpdate()\n"
        "  self.n = self.n + 1\n"
        "  if self.n % 29 < 7 then self.rb:applyForceToCenter(Vector2(40 * math.sin(self.n * 0.13), 0), true) end\n"
        "  if self.n == 40 then self.rb:applyLinearImpulseToCenter(Vector2(-3, 6), true) end\n"
        "end\n"
        "return M\n";
    const char* LIFT_2D =
        "local M = {}\n"
        "function M:init() self.rb = Rigidbody2D(self.scene, self.entity); self.n = 0; self.base = GameObject(self.scene, self.entity).position; RegisterEngineEvent(self, 'onFixedUpdate') end\n"
        "function M:onFixedUpdate()\n"
        "  self.n = self.n + 1\n"
        "  self.rb:movePosition(Vector2(self.base.x + 96 * math.sin(self.n * 0.04), self.base.y + 32 * math.sin(self.n * 0.07)))\n"
        "end\n"
        "return M\n";

    struct Fnv {
        uint64_t value = 1469598103934665603ull;
        void add(float f) {
            uint32_t bits;
            std::memcpy(&bits, &f, sizeof(bits));
            for (int i = 0; i < 4; i++) {
                value ^= (bits >> (i * 8)) & 0xffu;
                value *= 1099511628211ull;
            }
        }
    };

    // the hash of the scene after each frame, and the fixed steps run by then
    struct Trace {
        std::vector<uint64_t> hashes;
        std::vector<uint64_t> steps;
        // after the first frame: each body's pose and velocity, for the report of a difference
        std::vector<std::string> firstFrame;

        // the hash after `step` fixed steps (0 when no frame ended there)
        uint64_t atStep(uint64_t step) const {
            for (size_t i = 0; i < steps.size(); i++) {
                if (steps[i] == step) return hashes[i];
            }
            return 0;
        }
    };

    class SimulationDeterminism : public ScriptTest {
    protected:
        float previousUpdateTime = 0.0f;
        std::vector<Entity> bodies;
        uint64_t stepsRun = 0;
        // the levels' inputs from C++ instead of their Lua scripts (runRebuilt): the same per step,
        // whatever the script runtime does with GameObjects made in a scene that ran before
        struct Driven {
            Entity entity;
            std::string script;
            Vector3 base;
            int steps = 0;
        };
        bool scriptedInputs = true;
        Scene* drivenScene = nullptr;
        std::vector<Driven> driven;

        // the scripts' work (PUSHER_3D, LIFT_3D, PUSHER_2D, LIFT_2D) for one fixed step
        void driveInputs() {
            for (Driven& d : driven) {
                const int n = ++d.steps;
                const double t = n;
                if (d.script == "Lift3D") {
                    Rigidbody(drivenScene, d.entity).movePosition(Vector3(d.base.x + 2.0f * (float)std::sin(t * 0.03), d.base.y + 0.5f * (float)std::sin(t * 0.05), d.base.z));
                } else if (d.script == "Pusher3D") {
                    Rigidbody rb(drivenScene, d.entity);
                    if (n % 37 < 9) rb.applyForce(Vector3(1500.0f * (float)std::sin(t * 0.1), 0.0f, 900.0f));
                    if (n == 50) rb.applyImpulse(Vector3(0.0f, 2500.0f, -400.0f));
                } else if (d.script == "Lift2D") {
                    Rigidbody2D(drivenScene, d.entity).movePosition(Vector2(d.base.x + 96.0f * (float)std::sin(t * 0.04), d.base.y + 32.0f * (float)std::sin(t * 0.07)));
                } else if (d.script == "Pusher2D") {
                    Rigidbody2D rb(drivenScene, d.entity);
                    if (n % 29 < 7) rb.applyForceToCenter(Vector2(40.0f * (float)std::sin(t * 0.13), 0.0f), true);
                    if (n == 40) rb.applyLinearImpulseToCenter(Vector2(-3.0f, 6.0f), true);
                }
            }
        }

        void input(Scene* scene, Entity e, const std::string& script) {
            if (scriptedInputs) {
                addScript(scene, e, script);
                return;
            }
            drivenScene = scene;
            driven.push_back({e, script, scene->getComponent<Transform>(e).position, 0});
        }

        void SetUp() override {
            ScriptTest::SetUp();
            previousUpdateTime = Engine::getUpdateTime();
            Engine::setUpdateTime((float)STEP);
            writeScript("Pusher3D", PUSHER_3D);
            writeScript("Lift3D", LIFT_3D);
            writeScript("Pusher2D", PUSHER_2D);
            writeScript("Lift2D", LIFT_2D);
            Engine::onFixedUpdate.add("determinism-steps", std::function<void()>([this]() {
                stepsRun++;
                driveInputs();
            }));
        }

        void TearDown() override {
            Engine::onFixedUpdate.remove("determinism-steps");
            Engine::setUpdateTime(previousUpdateTime);
            ScriptTest::TearDown();
        }

        Entity body3D(Scene* scene, const std::string& name, const Vector3& position, BodyType type, const Collider3D& collider) {
            const Entity e = entity(scene, name);
            Transform& transform = scene->getComponent<Transform>(e);
            transform.position = position;
            transform.rotation = Quaternion(17.0f * (float)bodies.size(), Vector3(0.3f, 1.0f, 0.2f).normalized());
            RigidbodyComponent body;
            body.type = type;
            body.colliders.push_back(collider);
            scene->addComponent<RigidbodyComponent>(e, body);
            bodies.push_back(e);
            return e;
        }

        static Collider3D box(const Vector3& size) {
            Collider3D collider;
            collider.type = Collider3DType::BOX;
            collider.width = size.x;
            collider.height = size.y;
            collider.depth = size.z;
            return collider;
        }

        // an irregular hull, different per body
        static Collider3D hull(int seed) {
            Collider3D collider;
            collider.type = Collider3DType::CONVEX_HULL;
            collider.source = Collider3DSource::RAW_VERTICES;
            for (int i = 0; i < 14; i++) {
                const float a = (float)i * 2.399963f + (float)seed;
                const float y = -0.5f + (float)i / 13.0f;
                const float r = 0.35f + 0.15f * std::sin((float)(i * 7 + seed));
                collider.vertices.push_back(Vector3(r * std::cos(a), y * (0.8f + 0.05f * (float)seed), r * std::sin(a)));
            }
            return collider;
        }

        // the 3D level: a floor, a pile of boxes and hulls, a lift and a pushed box (ids from first)
        void level3D(Scene* scene) {
            body3D(scene, "Floor", Vector3(0, -0.5f, 0), BodyType::STATIC, box(Vector3(40, 1, 40)));
            for (int i = 0; i < 12; i++) {
                const float x = (float)(i % 4) * 1.05f - 1.5f;
                const float y = 0.6f + (float)(i / 4) * 1.1f;
                body3D(scene, "Box" + std::to_string(i), Vector3(x + 0.07f * (float)(i % 3), y, 0.1f * (float)(i % 2)), BodyType::DYNAMIC,
                       box(Vector3(1, 1, 1)));
            }
            for (int i = 0; i < 6; i++) {
                body3D(scene, "Hull" + std::to_string(i), Vector3(-1.0f + 0.45f * (float)i, 4.5f + 0.8f * (float)i, -0.3f + 0.1f * (float)i),
                       BodyType::DYNAMIC, hull(i));
            }
            const Entity lift = body3D(scene, "Lift", Vector3(3, 0.3f, 3), BodyType::KINEMATIC, box(Vector3(2, 0.2f, 2)));
            input(scene, lift, "Lift3D");
            body3D(scene, "Rider", Vector3(3, 1.0f, 3), BodyType::DYNAMIC, box(Vector3(0.5f, 0.5f, 0.5f)));
            const Entity pushed = body3D(scene, "Pushed", Vector3(-4, 0.6f, -2), BodyType::DYNAMIC, box(Vector3(1, 1, 1)));
            input(scene, pushed, "Pusher3D");
        }

        Entity body2D(Scene* scene, const std::string& name, const Vector3& position, BodyType type) {
            const Entity e = entity(scene, name);
            scene->getComponent<Transform>(e).position = position;
            Rigidbody2DComponent body;
            body.type = type;
            scene->addComponent<Rigidbody2DComponent>(e, body);
            bodies.push_back(e);
            return e;
        }

        // the 2D level (points, 64 a metre): a ground with a 45-degree ramp and a step, circles
        // and boxes dropped on it, a lift with a box on it and a pushed ball
        void level2D(Scene* scene) {
            const Entity ground = body2D(scene, "Ground", Vector3(0, 0, 0), BodyType::STATIC);
            Rigidbody2D(scene, ground).createChainCollider({Vector2(-640, 400), Vector2(-640, 0), Vector2(-128, 0), Vector2(64, 192), Vector2(256, 192),
                                                           Vector2(256, 128), Vector2(640, 128), Vector2(640, 400)}, false);
            for (int i = 0; i < 10; i++) {
                const Entity e = body2D(scene, "Drop" + std::to_string(i), Vector3(-200.0f + 37.0f * (float)i, 300.0f + 41.0f * (float)i, 0), BodyType::DYNAMIC);
                if (i % 2 == 0) {
                    Rigidbody2D(scene, e).createCircleCollider(Vector2(0, 0), 14.0f + (float)i);
                } else {
                    Rigidbody2D(scene, e).createCenteredBoxCollider(28.0f, 20.0f + (float)i);
                }
            }
            const Entity lift = body2D(scene, "Lift", Vector3(420, 200, 0), BodyType::KINEMATIC);
            Rigidbody2D(scene, lift).createCenteredBoxCollider(128.0f, 16.0f);
            input(scene, lift, "Lift2D");
            const Entity rider = body2D(scene, "Rider", Vector3(420, 240, 0), BodyType::DYNAMIC);
            Rigidbody2D(scene, rider).createCenteredBoxCollider(24.0f, 24.0f);
            const Entity ball = body2D(scene, "Ball", Vector3(-500, 40, 0), BodyType::DYNAMIC);
            Rigidbody2D(scene, ball).createCircleCollider(Vector2(0, 0), 20.0f);
            input(scene, ball, "Pusher2D");
        }

        // a body's pose and velocity, as floats
        std::vector<float> bodyState(Scene* scene, Entity e) {
            if (scene->findComponent<RigidbodyComponent>(e)) {
                Rigidbody rb(scene, e);
                const Vector3 p = rb.getPosition();
                const Quaternion q = rb.getRotation();
                const Vector3 v = rb.getLinearVelocity();
                const Vector3 w = rb.getAngularVelocity();
                return {p.x, p.y, p.z, q.w, q.x, q.y, q.z, v.x, v.y, v.z, w.x, w.y, w.z};
            }
            if (scene->findComponent<Rigidbody2DComponent>(e)) {
                Rigidbody2D rb(scene, e);
                const Vector2 p = rb.getPosition();
                const Vector2 v = rb.getLinearVelocity();
                return {p.x, p.y, rb.getAngle(), v.x, v.y, rb.getAngularVelocity()};
            }
            return {};
        }

        uint64_t hashBodies(Scene* scene) {
            Fnv fnv;
            for (Entity e : bodies) {
                for (float f : bodyState(scene, e)) fnv.add(f);
            }
            return fnv.value;
        }

        std::vector<std::string> describeBodies(Scene* scene) {
            std::vector<std::string> out;
            for (Entity e : bodies) {
                std::string line = scene->getEntityName(e);
                char number[32];
                for (float f : bodyState(scene, e)) {
                    std::snprintf(number, sizeof(number), " %.9g", f);
                    line += number;
                }
                out.push_back(line);
            }
            return out;
        }

        // `frames` frames of `stepsPerFrame` fixed steps each
        void runFrames(Scene* scene, Trace& trace, int stepsPerFrame, int frames) {
            Engine::setFixedDeltatime(STEP * stepsPerFrame);
            for (int i = 0; i < frames; i++) {
                frame();
                trace.hashes.push_back(hashBodies(scene));
                if (trace.firstFrame.empty()) trace.firstFrame = describeBodies(scene);
                trace.steps.push_back(stepsRun);
            }
        }

        // a fresh scene with the level, run for `steps` fixed steps
        template <typename Level>
        Trace run(Level level, int stepsPerFrame, int steps) {
            Engine::removeAllScenes();
            bodies.clear();
            stepsRun = 0;
            // the clocks start with the run, as a Play's and a game's do: a part of a fixed step an
            // earlier test's frames left would add a step to the first frame
            Engine::restartGameClocks();
            Scene* scene = newScene();
            level(scene);
            LuaBinding::initializeLuaScripts(scene);
            Engine::setScene(scene);
            Trace trace;
            runFrames(scene, trace, stepsPerFrame, steps / stepsPerFrame);
            EXPECT_EQ(stepsRun, (uint64_t)steps) << "a frame delta of " << stepsPerFrame << " steps runs that many";
            return trace;
        }

        // the same level again in the same scene, as the editor's Play stop and start do it: the
        // GameObjects put back where they were, their scripts made again, the worlds restarted
        template <typename Level>
        Trace runAfterRestart(Level level, int steps) {
            Engine::removeAllScenes();
            bodies.clear();
            stepsRun = 0;
            Engine::restartGameClocks();
            Scene* scene = newScene();
            level(scene);
            std::vector<Transform> initial;
            for (Entity e : bodies) initial.push_back(scene->getComponent<Transform>(e));
            LuaBinding::initializeLuaScripts(scene);
            Engine::setScene(scene);
            Trace before;
            runFrames(scene, before, 1, steps / 2);
            LuaBinding::cleanupLuaScripts(scene);
            for (size_t i = 0; i < bodies.size(); i++) {
                Transform& transform = scene->getComponent<Transform>(bodies[i]);
                transform.position = initial[i].position;
                transform.rotation = initial[i].rotation;
                transform.needUpdate = true;
                // the editor's frames between a Play's stop and the next start resolve them
                scene->getSystem<RenderSystem>()->updateTransform(transform, bodies[i]);
                transform.needUpdate = false;
            }
            scene->getSystem<PhysicsSystem>()->restartWorlds();
            LuaBinding::initializeLuaScripts(scene);
            stepsRun = 0;
            Trace trace;
            runFrames(scene, trace, 1, steps);
            return trace;
        }

        // the first body whose state after the first frame differs
        static std::string firstBodyDifference(const Trace& a, const Trace& b) {
            for (size_t i = 0; i < a.firstFrame.size() && i < b.firstFrame.size(); i++) {
                if (a.firstFrame[i] != b.firstFrame[i]) return a.firstFrame[i] + "  vs  " + b.firstFrame[i];
            }
            return "";
        }

        // a level rebuilt in place (#463): a scene running with a player body that stays, the level
        // made after `history` (other levels and the same one run, their GameObjects destroyed
        // with their scripts, the player knocked about), the player put back where it started,
        // scene:rebuildPhysics() before the level's first step, then `steps` steps. With an empty history it is the
        // level's first load in a fresh Play
        template <typename Player, typename Level>
        Trace runRebuilt(Player player, Level level, const std::vector<Level>& history, int steps) {
            Engine::removeAllScenes();
            bodies.clear();
            stepsRun = 0;
            // the clocks start with the run, as in run(): a part of a fixed step an earlier test's
            // frames left (CoroutineTest's Engine::systemDraw) added a step to the first frame
            Engine::restartGameClocks();
            scriptedInputs = false;
            driven.clear();
            Scene* scene = newScene();
            const Entity kept = player(scene);
            const Transform start = scene->getComponent<Transform>(kept);
            Engine::setScene(scene);
            setScene("rebuildScene", scene);
            auto clearLevel = [&]() {
                for (Entity e : bodies) {
                    if (e != kept) lua("GameObject.destroy(GameObject(rebuildScene, " + std::to_string(e) + "))");
                }
                bodies.assign(1, kept);
                driven.clear();
                frame();
            };
            Trace before;
            for (const Level& earlier : history) {
                earlier(scene);
                LuaBinding::initializeLuaScripts(scene);
                runFrames(scene, before, 1, 40);
                clearLevel();
            }
            level(scene);
            LuaBinding::initializeLuaScripts(scene);
            Transform& transform = scene->getComponent<Transform>(kept);
            transform.position = start.position;
            transform.rotation = start.rotation;
            transform.needUpdate = true;
            scene->getSystem<RenderSystem>()->updateTransform(transform, kept);
            transform.needUpdate = false;
            EXPECT_EQ(lua("return rebuildScene:rebuildPhysics()"), "true") << "outside the physics step it rebuilds at once";
            lua("rebuildScene = nil");
            stepsRun = 0;
            Trace trace;
            runFrames(scene, trace, 1, steps);
            driven.clear();
            scriptedInputs = true;
            return trace;
        }

        Entity player2D(Scene* scene) {
            const Entity e = body2D(scene, "Player", Vector3(-320, 200, 0), BodyType::DYNAMIC);
            Rigidbody2D(scene, e).createCenteredBoxCollider(30.0f, 40.0f);
            return e;
        }

        Entity player3D(Scene* scene) {
            return body3D(scene, "Player", Vector3(6, 1.5f, 6), BodyType::DYNAMIC, box(Vector3(0.8f, 1.6f, 0.8f)));
        }

        // another 2D level: other bodies in other places
        void otherLevel2D(Scene* scene) {
            const Entity ground = body2D(scene, "Floor", Vector3(0, -40, 0), BodyType::STATIC);
            Rigidbody2D(scene, ground).createCenteredBoxCollider(1600.0f, 40.0f);
            for (int i = 0; i < 6; i++) {
                const Entity e = body2D(scene, "Crate" + std::to_string(i), Vector3(-300.0f + 90.0f * (float)i, 120.0f + 30.0f * (float)i, 0), BodyType::DYNAMIC);
                Rigidbody2D(scene, e).createCenteredBoxCollider(40.0f, 40.0f);
            }
        }

        void otherLevel3D(Scene* scene) {
            body3D(scene, "Floor", Vector3(0, -1.0f, 0), BodyType::STATIC, box(Vector3(30, 1, 30)));
            for (int i = 0; i < 6; i++) {
                body3D(scene, "Crate" + std::to_string(i), Vector3(-2.0f + 0.9f * (float)i, 1.0f + 1.2f * (float)i, 0.5f), BodyType::DYNAMIC, box(Vector3(1, 1, 1)));
            }
        }

        static size_t firstDifference(const Trace& a, const Trace& b) {
            for (size_t i = 0; i < a.hashes.size() && i < b.hashes.size(); i++) {
                if (a.hashes[i] != b.hashes[i]) return i;
            }
            return a.hashes.size() == b.hashes.size() ? (size_t)-1 : std::min(a.hashes.size(), b.hashes.size());
        }

        // after every frame of `coarse`, its hash is the one `fine` had after the same steps
        static int firstStepDifference(const Trace& fine, const Trace& coarse) {
            for (size_t i = 0; i < coarse.hashes.size(); i++) {
                if (fine.atStep(coarse.steps[i]) != coarse.hashes[i]) return (int)coarse.steps[i];
            }
            return -1;
        }

    };

    constexpr int STEPS = 256;

}

TEST_F(SimulationDeterminism, Same3DRunTwiceIsBitIdentical) {
    auto level = [this](Scene* scene) { level3D(scene); };
    const Trace first = run(level, 1, STEPS);
    const Trace second = run(level, 1, STEPS);
    EXPECT_EQ(firstDifference(first, second), (size_t)-1) << "the second run left the first at frame " << firstDifference(first, second);
    EXPECT_NE(first.hashes.front(), first.hashes.back()) << "the scene moved";
}

// What an earlier frame left of a fixed step (another test's, run before in the same process: CI's
// editor-2 shard failed with 257 steps for 256) adds no step: each run starts its clocks
TEST_F(SimulationDeterminism, ALeftoverPartOfAStepAddsNoStep) {
    auto level = [this](Scene* scene) { level3D(scene); };
    const Trace first = run(level, 1, STEPS);
    // an earlier test's longer fixed step: 1.5 of this test's steps left in the accumulator
    Engine::setUpdateTime((float)(STEP * 2.0));
    Engine::setFixedDeltatime(STEP * 1.5);
    frame();
    Engine::setUpdateTime((float)STEP);
    const Trace second = run(level, 1, STEPS);
    EXPECT_EQ(firstDifference(first, second), (size_t)-1) << "the second run left the first at frame " << firstDifference(first, second);
}

TEST_F(SimulationDeterminism, Same2DRunTwiceIsBitIdentical) {
    auto level = [this](Scene* scene) { level2D(scene); };
    const Trace first = run(level, 1, STEPS);
    const Trace second = run(level, 1, STEPS);
    EXPECT_EQ(firstDifference(first, second), (size_t)-1) << "the second run left the first at frame " << firstDifference(first, second);
    EXPECT_NE(first.hashes.front(), first.hashes.back()) << "the scene moved";
}

TEST_F(SimulationDeterminism, Same3DRunWithManyStepsPerFrameIsBitIdentical) {
    auto level = [this](Scene* scene) { level3D(scene); };
    const Trace one = run(level, 1, STEPS);
    for (int steps : {4, 16}) {
        const Trace many = run(level, steps, STEPS);
        const Trace again = run(level, steps, STEPS);
        EXPECT_EQ(firstDifference(many, again), (size_t)-1) << steps << " steps a frame, run twice";
        EXPECT_EQ(firstStepDifference(one, many), -1) << steps << " steps a frame against one: they differ after that many steps";
    }
}

TEST_F(SimulationDeterminism, Same2DRunWithManyStepsPerFrameIsBitIdentical) {
    auto level = [this](Scene* scene) { level2D(scene); };
    const Trace one = run(level, 1, STEPS);
    for (int steps : {4, 16}) {
        const Trace many = run(level, steps, STEPS);
        const Trace again = run(level, steps, STEPS);
        EXPECT_EQ(firstDifference(many, again), (size_t)-1) << steps << " steps a frame, run twice";
        EXPECT_EQ(firstStepDifference(one, many), -1) << steps << " steps a frame against one: they differ after that many steps";
    }
}

TEST_F(SimulationDeterminism, ARestarted3DWorldRunsALevelAsAFreshOne) {
    auto level = [this](Scene* scene) { level3D(scene); };
    const Trace fresh = run(level, 1, STEPS);
    const Trace reused = runAfterRestart(level, STEPS);
    EXPECT_EQ(firstDifference(fresh, reused), (size_t)-1) << "the level in restarted worlds left the fresh run at frame "
                                                          << firstDifference(fresh, reused) << "; after frame 0: "
                                                          << firstBodyDifference(fresh, reused);
}

TEST_F(SimulationDeterminism, ARestarted2DWorldRunsALevelAsAFreshOne) {
    auto level = [this](Scene* scene) { level2D(scene); };
    const Trace fresh = run(level, 1, STEPS);
    const Trace reused = runAfterRestart(level, STEPS);
    EXPECT_EQ(firstDifference(fresh, reused), (size_t)-1) << "the level in restarted worlds left the fresh run at frame "
                                                          << firstDifference(fresh, reused) << "; after frame 0: "
                                                          << firstBodyDifference(fresh, reused);
}

// #463: a level rebuilt in place inside one running scene, after other levels and after itself,
// runs bit for bit as its first load in a fresh Play once scene:rebuildPhysics() makes the worlds
// again from the components (the bodies in hierarchy order, still, where their Transforms are)
TEST_F(SimulationDeterminism, ALevelRebuiltInPlaceRunsAsAFreshPlay2D) {
    using Level = std::function<void(Scene*)>;
    auto player = [this](Scene* scene) { return player2D(scene); };
    const Level level = [this](Scene* scene) { level2D(scene); };
    const Level other = [this](Scene* scene) { otherLevel2D(scene); };
    const Trace fresh = runRebuilt(player, level, {}, STEPS);
    const Trace again = runRebuilt(player, level, {other, level, other}, STEPS);
    EXPECT_EQ(firstDifference(fresh, again), (size_t)-1) << "the rebuilt level left the fresh Play at frame "
                                                        << firstDifference(fresh, again) << "; after frame 0: "
                                                        << firstBodyDifference(fresh, again);
    EXPECT_NE(fresh.hashes.front(), fresh.hashes.back()) << "the level moved";
}

TEST_F(SimulationDeterminism, ALevelRebuiltInPlaceRunsAsAFreshPlay3D) {
    using Level = std::function<void(Scene*)>;
    auto player = [this](Scene* scene) { return player3D(scene); };
    const Level level = [this](Scene* scene) { level3D(scene); };
    const Level other = [this](Scene* scene) { otherLevel3D(scene); };
    const Trace fresh = runRebuilt(player, level, {}, STEPS);
    const Trace again = runRebuilt(player, level, {other, level, other}, STEPS);
    EXPECT_EQ(firstDifference(fresh, again), (size_t)-1) << "the rebuilt level left the fresh Play at frame "
                                                        << firstDifference(fresh, again) << "; after frame 0: "
                                                        << firstBodyDifference(fresh, again);
    EXPECT_NE(fresh.hashes.front(), fresh.hashes.back()) << "the level moved";
}

// what scripts see of a rebuild: no collision Exit or Enter for the contacts that still touch, the
// same Rigidbody2D handle working, a raycast in the same frame hitting the new ground, the
// velocities zeroed (kept with rebuildPhysics(true)), and a call from a contact callback deferred
// to the end of that step (it returns false)
TEST_F(SimulationDeterminism, ARebuildKeepsWhatScriptsHold) {
    writeScript("ContactCount",
        "local M = {}\n"
        "function M:init() contacts = { enter = 0, exit = 0 } end\n"
        "function M:onCollisionEnter2D(c) contacts.enter = contacts.enter + 1 end\n"
        "function M:onCollisionExit2D(c) contacts.exit = contacts.exit + 1 end\n"
        "return M\n");
    Engine::setFixedDeltatime(STEP);
    Scene* scene = newScene();
    const Entity ground = body2D(scene, "Ground", Vector3(0, 0, 0), BodyType::STATIC);
    Rigidbody2D(scene, ground).createCenteredBoxCollider(2000.0f, 40.0f);
    const Entity crate = body2D(scene, "Crate", Vector3(0, 60, 0), BodyType::DYNAMIC);
    Rigidbody2D(scene, crate).createCenteredBoxCollider(40.0f, 40.0f);
    addScript(scene, crate, "ContactCount");
    const Entity mover = body2D(scene, "Mover", Vector3(-600, 400, 0), BodyType::DYNAMIC);
    Rigidbody2D(scene, mover).createCircleCollider(Vector2(0, 0), 10.0f);
    Rigidbody2D(scene, mover).setGravityScale(0.0f);
    LuaBinding::initializeLuaScripts(scene);
    Engine::setScene(scene);
    setScene("keepScene", scene);
    lua("crateBody = Rigidbody2D(keepScene, " + std::to_string(crate) + ")");
    for (int i = 0; i < 90; i++) frame();
    ASSERT_EQ(lua("return contacts.enter .. ' ' .. contacts.exit"), "1 0") << "the crate landed and rests";
    Rigidbody2D(scene, mover).setLinearVelocity(Vector2(120.0f, 0.0f));
    frame();

    // kept: the moving body goes on as fast
    const Vector2 moving = Rigidbody2D(scene, mover).getLinearVelocity();
    EXPECT_EQ(lua("return keepScene:rebuildPhysics(true)"), "true");
    EXPECT_EQ(Rigidbody2D(scene, mover).getLinearVelocity().x, moving.x) << "rebuildPhysics(true) keeps the velocity";
    // default: still
    EXPECT_EQ(lua("return keepScene:rebuildPhysics()"), "true");
    EXPECT_EQ(Rigidbody2D(scene, mover).getLinearVelocity().x, 0.0f) << "rebuildPhysics() makes the bodies still";
    // the handle a script kept, and a query in the same frame
    EXPECT_EQ(lua("return string.format('%.0f', crateBody.position.y)"), "40") << "the old handle reads the new body";
    EXPECT_EQ(lua("local hit = Physics2D.raycast(keepScene, Vector2(300, 200), Vector2(0, -1), 1000) return hit ~= nil and hit.hit"), "true")
        << "a raycast right after the rebuild hits the new ground";
    for (int i = 0; i < 30; i++) frame();
    EXPECT_EQ(lua("return contacts.enter .. ' ' .. contacts.exit"), "1 0") << "no Exit, no second Enter for a contact that still touches";

    // from a contact callback: after the step
    writeScript("RebuildOnHit",
        "local M = {}\n"
        "function M:onCollisionEnter2D(c) rebuildAnswer = tostring(self.scene:rebuildPhysics()) end\n"
        "return M\n");
    const Entity ball = body2D(scene, "Ball", Vector3(200, 200, 0), BodyType::DYNAMIC);
    Rigidbody2D(scene, ball).createCircleCollider(Vector2(0, 0), 12.0f);
    addScript(scene, ball, "RebuildOnHit");
    LuaBinding::initializeLuaScripts(scene);
    for (int i = 0; i < 120 && lua("return rebuildAnswer") == ""; i++) frame();
    EXPECT_EQ(lua("return rebuildAnswer"), "false") << "inside the step's callbacks the rebuild is deferred";
    EXPECT_EQ(Rigidbody2D(scene, ball).getLinearVelocity().y, 0.0f) << "and ran when the step was over";
    lua("keepScene = nil; crateBody = nil; contacts = nil; rebuildAnswer = nil");
}

}  // namespace SimulationDeterminismTest_cpp
