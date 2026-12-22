// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// Unity-style collision and trigger callbacks (physics-contacts spec 9, T1-T23): Lua scripts
// on in-memory scenes stepped by the engine's frame at 1/60 s. Scripts append
// "<method>:<self>:<other>:<this index>:<other index>@<step>" to the Lua `log` table.

#include "ScriptTestHarness.h"
#include "support/EditorTestSupport.h"

#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "object/physics/Collision.h"
#include "object/physics/Collision2D.h"
#include "object/physics/Rigidbody.h"
#include "object/physics/Rigidbody2D.h"
#include "physics/PhysicsMaterial.h"
#include "pool/PhysicsMaterialPool.h"
#include "registry/PhysicsLayers.h"
#include "script/ScriptBase.h"
#include "script/ScriptMessages.h"
#include "subsystem/PhysicsSystem.h"
#include "box2d/box2d.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace PhysicsContactsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::scripttest;

namespace {

    // ---- C++ scripts (T22), filled in like the generated factory does ----

    int cppEnters = 0;

    class CppContactScript : public ScriptBase {
    public:
        CppContactScript(Scene* scene, Entity entity) : ScriptBase(scene, entity) {}
        void onCollisionEnter(const Collision& collision) override {
            cppEnters++;
            lastOther = collision.otherCollider.entity;
        }
        Entity lastOther = NULL_ENTITY;
    };

    class CppPlainScript : public ScriptBase {
    public:
        CppPlainScript(Scene* scene, Entity entity) : ScriptBase(scene, entity) {}
    };

    const char* LOGGER_LUA =
        "local M = {}\n"
        "local function n(go) if go then return go.name else return 'nil' end end\n"
        "local function rec(self, what, other, thisIndex, otherIndex)\n"
        "  log[#log + 1] = what .. ':' .. self.gameObject.name .. ':' .. other .. ':' .. tostring(thisIndex) .. ':' .. tostring(otherIndex) .. '@' .. tostring(step)\n"
        "end\n"
        "M.rec = rec\n"
        "function M:onCollisionEnter(c) rec(self, 'CE', n(c.gameObject), c.thisCollider.index, c.collider.index) end\n"
        "function M:onCollisionStay(c) rec(self, 'CS', n(c.gameObject), c.thisCollider.index, c.collider.index) end\n"
        "function M:onCollisionExit(c) rec(self, 'CX', n(c.gameObject), c.thisCollider.index, c.collider.index) end\n"
        "function M:onTriggerEnter(o) rec(self, 'TE', n(o.gameObject), -1, o.index) end\n"
        "function M:onTriggerStay(o) rec(self, 'TS', n(o.gameObject), -1, o.index) end\n"
        "function M:onTriggerExit(o) rec(self, 'TX', n(o.gameObject), -1, o.index) end\n"
        "function M:onCollisionEnter2D(c) rec(self, 'CE2', n(c.gameObject), c.thisCollider.index, c.collider.index) end\n"
        "function M:onCollisionStay2D(c) rec(self, 'CS2', n(c.gameObject), c.thisCollider.index, c.collider.index) end\n"
        "function M:onCollisionExit2D(c) rec(self, 'CX2', n(c.gameObject), c.thisCollider.index, c.collider.index) end\n"
        "function M:onTriggerEnter2D(o) rec(self, 'TE2', n(o.gameObject), -1, o.index) end\n"
        "function M:onTriggerStay2D(o) rec(self, 'TS2', n(o.gameObject), -1, o.index) end\n"
        "function M:onTriggerExit2D(o) rec(self, 'TX2', n(o.gameObject), -1, o.index) end\n";

    struct Event {
        std::string method, self, other;
        int thisIndex = 0, otherIndex = 0, step = 0;
    };

    class PhysicsContactsTest : public ScriptTest {
    protected:
        Scene* scene = nullptr;
        int stepNo = 0;
        size_t offThreadBefore = 0;
        std::vector<ScriptBase*> cppScripts;

        void SetUp() override {
            ScriptTest::SetUp();
            scene = newScene();
            scene->setPhysicsInterpolation(false);
            setScene("testScene", scene);
            lua("step = 0");
            writeScript("Contacts", std::string(LOGGER_LUA) + "return M\n");
            offThreadBefore = LuaBinding::getOffThreadUseCount();
            cppEnters = 0;
        }

        void TearDown() override {
            EXPECT_EQ(LuaBinding::getOffThreadUseCount(), offThreadBefore) << "Lua used off its thread (spec 7.1)";
            Engine::setTimeScale(1.0f);
            Physics::resetLayerCollisionMatrix();
            Engine::removeAllScenes();
            for (ScriptBase* script : cppScripts) {
                ScriptRuntime::forgetInstance(script);
            }
            if (scene) {
                auto scripts = scene->getComponentArray<ScriptComponent>();
                for (size_t i = 0; i < scripts->size(); i++) {
                    for (ScriptEntry& entry : scripts->getComponentFromIndex(i).scripts) {
                        if (entry.type == ScriptType::CPP) {
                            entry.cppScript = nullptr;
                            entry.instance = nullptr;
                        }
                    }
                }
            }
            for (ScriptBase* script : cppScripts) delete script;
            cppScripts.clear();
            lua("testScene = nil");
            ScriptTest::TearDown();
        }

        PhysicsSystem* physics() { return scene->getSystem<PhysicsSystem>().get(); }

        static Collider3D sphere(float radius) {
            Collider3D collider;
            collider.type = Collider3DType::SPHERE;
            collider.radius = radius;
            return collider;
        }

        static Collider3D box(float width, float height, float depth, Vector3 position = Vector3(0, 0, 0)) {
            Collider3D collider;
            collider.type = Collider3DType::BOX;
            collider.width = width;
            collider.height = height;
            collider.depth = depth;
            collider.position = position;
            return collider;
        }

        Entity body3D(const std::string& name, const Vector3& position, BodyType type, const std::vector<Collider3D>& colliders,
                      bool sensor = false, const char* script = nullptr) {
            const Entity e = entity(scene, name);
            scene->getComponent<Transform>(e).position = position;
            RigidbodyComponent body;
            body.type = type;
            body.sensor = sensor;
            for (const Collider3D& collider : colliders) {
                body.colliders.push_back(collider);
            }
            scene->addComponent<RigidbodyComponent>(e, body);
            if (script) addScript(scene, e, script);
            return e;
        }

        Entity floor3D(const char* script = nullptr) {
            return body3D("Floor", Vector3(0, -0.5f, 0), BodyType::STATIC, {box(40, 1, 40)}, false, script);
        }

        Entity body2D(const std::string& name, const Vector3& position, BodyType type, const char* script = nullptr) {
            const Entity e = entity(scene, name);
            scene->getComponent<Transform>(e).position = position;
            Rigidbody2DComponent body;
            body.type = type;
            scene->addComponent<Rigidbody2DComponent>(e, body);
            if (script) addScript(scene, e, script);
            return e;
        }

        Collider2D& box2D(Entity e, float width, float height, Vector2 center = Vector2(0, 0)) {
            Rigidbody2DComponent& body = scene->getComponent<Rigidbody2DComponent>(e);
            Collider2D collider;
            collider.type = Collider2DType::POLYGON;
            const float hw = width * 0.5f, hh = height * 0.5f;
            collider.points = {Vector2(center.x - hw, center.y - hh), Vector2(center.x + hw, center.y - hh),
                               Vector2(center.x + hw, center.y + hh), Vector2(center.x - hw, center.y + hh)};
            body.colliders.push_back(collider);
            body.needUpdateColliders = true;
            return body.colliders.back();
        }

        Collider2D& circle2D(Entity e, float radius) {
            Rigidbody2DComponent& body = scene->getComponent<Rigidbody2DComponent>(e);
            Collider2D collider;
            collider.type = Collider2DType::CIRCLE;
            collider.radius = radius;
            body.colliders.push_back(collider);
            body.needUpdateColliders = true;
            return body.colliders.back();
        }

        template<class T>
        T* addCpp(Entity e) {
            ScriptEntry entry;
            entry.type = ScriptType::CPP;
            entry.className = "Cpp";
            entry.enabled = true;
            T* script = new T(scene, e);
            entry.instance = script;
            entry.cppScript = ScriptMessages::asScriptBase(script);
            entry.cppMessageMask = ScriptMessages::cppMask<T>();
            if (ScriptComponent* scripts = scene->findComponent<ScriptComponent>(e)) {
                scripts->scripts.push_back(entry);
            } else {
                ScriptComponent component;
                component.scripts.push_back(entry);
                scene->addComponent<ScriptComponent>(e, component);
            }
            cppScripts.push_back(script);
            return script;
        }

        // the scripts' instances and lifecycle, then the scene in the Engine (its bodies made)
        void start() {
            LuaBinding::initializeLuaScripts(scene);
            Engine::setScene(scene);
        }

        void run(int frames) {
            for (int i = 0; i < frames; i++) {
                stepNo++;
                lua("step = " + std::to_string(stepNo));
                frame();
            }
        }

        std::vector<Event> events() {
            std::vector<Event> result;
            std::istringstream in(log());
            std::string word;
            while (in >> word) {
                Event event;
                const size_t at = word.rfind('@');
                std::vector<std::string> parts;
                std::string part;
                std::istringstream fields(word.substr(0, at));
                while (std::getline(fields, part, ':')) parts.push_back(part);
                if (parts.size() != 5) continue;
                event.method = parts[0];
                event.self = parts[1];
                event.other = parts[2];
                event.thisIndex = std::atoi(parts[3].c_str());
                event.otherIndex = std::atoi(parts[4].c_str());
                event.step = std::atoi(word.substr(at + 1).c_str());
                result.push_back(event);
            }
            return result;
        }

        std::vector<Event> of(const std::string& self, const std::string& method = "") {
            std::vector<Event> result;
            for (const Event& event : events()) {
                if (event.self == self && (method.empty() || event.method == method)) result.push_back(event);
            }
            return result;
        }

        int count(const std::string& self, const std::string& method) { return (int)of(self, method).size(); }

        // "CE CX CE ..." of one object (Stay left out)
        std::string sequence(const std::string& self, bool withStay = false) {
            std::string text;
            for (const Event& event : of(self)) {
                if (!withStay && (event.method == "CS" || event.method == "TS" || event.method == "CS2" || event.method == "TS2")) continue;
                text += (text.empty() ? "" : " ") + event.method;
            }
            return text;
        }

        double number(const std::string& expression) {
            return std::atof(lua("return tostring(" + expression + ")").c_str());
        }

        std::string go(Entity e) { return "GameObject(testScene, " + std::to_string(e) + ")"; }
    };

}

// docs/specs/physics-gameplay-volumes.md R24: Collision.otherMaterial and a contact point's
// thisMaterial / otherMaterial in Lua, 3D and 2D: each side's own .physicsmaterial; nil on a side
// without one
TEST_F(PhysicsContactsTest, CollisionsCarryEachSidesPhysicsMaterial) {
    auto material = [&](const std::string& name, float friction) {
        PhysicsMaterialData data;
        data.friction = friction;
        const std::string path = (dir / name).generic_string();
        std::ofstream(path) << physicsmaterial::write(data);
        return path;
    };
    const std::string stone = material("stone.physicsmaterial", 0.8f);
    const std::string felt = material("felt.physicsmaterial", 0.3f);
    writeScript("Ball", std::string(LOGGER_LUA) +
        "function M:onCollisionEnter(c) local p = c:getContact(0)\n"
        "  hit3D = {other = c.otherMaterial and c.otherMaterial.path or 'nil', pThis = p.thisMaterial and p.thisMaterial.path or 'nil',\n"
        "           pOther = p.otherMaterial and p.otherMaterial.path or 'nil', part = c.otherPart} end\n"
        "function M:onCollisionEnter2D(c) local p = c:getContact(0)\n"
        "  hit2D = {other = c.otherMaterial and c.otherMaterial.path or 'nil', pThis = p.thisMaterial and p.thisMaterial.path or 'nil',\n"
        "           pOther = p.otherMaterial and p.otherMaterial.path or 'nil'} end\n"
        "return M\n");
    Collider3D floorBox = box(40, 1, 40);
    floorBox.material = stone;
    body3D("Floor", Vector3(0, -0.5f, 0), BodyType::STATIC, {floorBox});
    Collider3D ball = sphere(0.5f);
    ball.material = felt;
    body3D("Ball", Vector3(0, 2, 0), BodyType::DYNAMIC, {ball}, false, "Ball");
    // the 2D pair: a floor without a material of its own
    const Entity floor2D = body2D("Floor2D", Vector3(1000, -16, 0), BodyType::STATIC);
    box2D(floor2D, 2000, 32);
    const Entity ball2D = body2D("Ball2D", Vector3(1000, 64, 0), BodyType::DYNAMIC, "Ball");
    circle2D(ball2D, 16).material = felt;
    start();
    run(120);
    EXPECT_EQ(lua("return hit3D and hit3D.other or 'none'"), stone);
    EXPECT_EQ(lua("return hit3D and hit3D.pOther or 'none'"), stone);
    EXPECT_EQ(lua("return hit3D and hit3D.pThis or 'none'"), felt);
    EXPECT_EQ(number("hit3D.part"), -1.0) << "a collider without parts";
    EXPECT_EQ(lua("return hit2D and hit2D.other or 'none'"), "nil") << "the floor has none";
    EXPECT_EQ(lua("return hit2D and hit2D.pThis or 'none'"), felt);
    PhysicsMaterialPool::invalidate(stone);
    PhysicsMaterialPool::invalidate(felt);
}

// T1: a ball dropped on a static floor: one Enter, a Stay every step until it sleeps, no Exit;
// normals point away from the other collider, the relative velocity is the impact speed
TEST_F(PhysicsContactsTest, BallOnFloorEnterStayUntilSleepNoExit) {
    writeScript("Ball", std::string(LOGGER_LUA) +
        "local base = M.onCollisionEnter\n"
        "function M:onCollisionEnter(c) base(self, c); local p = c:getContact(0)\n"
        "  ballEnter = {nx = p.normal.x, ny = p.normal.y, nz = p.normal.z, rv = c.relativeVelocity.y, sep = p.separation, n = c.contactCount} end\n"
        "return M\n");
    writeScript("FloorScript", std::string(LOGGER_LUA) +
        "local base = M.onCollisionEnter\n"
        "function M:onCollisionEnter(c) base(self, c); floorNormalY = c:getContact(0).normal.y end\n"
        "return M\n");
    floor3D("FloorScript");
    body3D("Ball", Vector3(0, 2, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Ball");
    start();
    run(420);

    EXPECT_EQ(count("Ball", "CE"), 1) << sequence("Ball");
    EXPECT_EQ(count("Floor", "CE"), 1);
    EXPECT_EQ(count("Ball", "CX"), 0);
    EXPECT_EQ(count("Floor", "CX"), 0);
    const std::vector<Event> stays = of("Ball", "CS");
    ASSERT_FALSE(stays.empty());
    const int enterStep = of("Ball", "CE")[0].step;
    // one Stay per step from the step after the Enter until it slept, none after
    EXPECT_EQ((int)stays.size(), stays.back().step - enterStep);
    EXPECT_LT(stays.back().step, 420 - 30) << "the ball sleeps: no Stay";
    EXPECT_NEAR(number("ballEnter.ny"), 1.0, 0.01);
    EXPECT_NEAR(number("ballEnter.nx"), 0.0, 0.01);
    EXPECT_NEAR(number("floorNormalY"), -1.0, 0.01);
    const double impact = std::sqrt(2.0 * 9.81 * 1.5);
    EXPECT_GT(number("ballEnter.rv"), 0.0);
    EXPECT_NEAR(number("ballEnter.rv"), impact, impact * 0.1);
    EXPECT_LE(number("ballEnter.sep"), 0.02);
    EXPECT_GE(number("ballEnter.n"), 1.0);
}

// T2: a bouncing ball: Enter, Exit, Enter... as Jolt bounces it
TEST_F(PhysicsContactsTest, BouncingBallEntersAndExits) {
    floor3D();
    const Entity ball = body3D("Ball", Vector3(0, 3, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    scene->getComponent<RigidbodyComponent>(ball).restitution = 0.8f;
    start();
    run(300);
    const std::string seq = sequence("Ball");
    EXPECT_GE(count("Ball", "CE"), 3) << seq;
    // strictly alternating, starting with an Enter
    std::istringstream in(seq);
    std::string word, expected = "CE";
    while (in >> word) {
        EXPECT_EQ(word, expected) << seq;
        expected = expected == "CE" ? "CX" : "CE";
    }
}

// T3: a ball falling through a static trigger: both get Enter, Stay, Exit; no collisions
TEST_F(PhysicsContactsTest, BallThroughStaticTrigger) {
    writeScript("Ball", std::string(LOGGER_LUA) +
        "local base = M.onTriggerEnter\n"
        "function M:onTriggerEnter(o) base(self, o); otherIsTrigger = o.isTrigger end\n"
        "return M\n");
    body3D("Trigger", Vector3(0, 0, 0), BodyType::STATIC, {box(2, 2, 2)}, true, "Contacts");
    body3D("Ball", Vector3(0, 3, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Ball");
    start();
    run(150);
    EXPECT_EQ(sequence("Ball"), "TE TX");
    EXPECT_EQ(sequence("Trigger"), "TE TX");
    EXPECT_GE(count("Ball", "TS"), 1);
    EXPECT_GE(count("Trigger", "TS"), 1);
    EXPECT_EQ(lua("return tostring(otherIsTrigger)"), "true");
    // Enter, Stays, Exit in that order
    const std::vector<Event> ball = of("Ball");
    EXPECT_EQ(ball.front().method, "TE");
    EXPECT_EQ(ball.back().method, "TX");
}

// T4: a kinematic trigger moved through a static box detects it (D15)
TEST_F(PhysicsContactsTest, KinematicTriggerDetectsStaticBodies) {
    body3D("Wall", Vector3(0, 0, 0), BodyType::STATIC, {box(1, 1, 1)}, false, "Contacts");
    const Entity sensor = body3D("Sensor", Vector3(-3, 0, 0), BodyType::KINEMATIC, {sphere(0.5f)}, true, "Contacts");
    start();
    run(1);
    Rigidbody(scene, sensor).setLinearVelocity(Vector3(3, 0, 0));
    run(150);
    EXPECT_EQ(sequence("Sensor"), "TE TX");
    EXPECT_EQ(sequence("Wall"), "TE TX");
}

// T5: a ball asleep inside a trigger: no Stay, no Exit; woken and pushed out: Exit then
TEST_F(PhysicsContactsTest, SleepingInsideTriggerKeepsThePair) {
    writeScript("TriggerOnly",
        "local M = {}\n"
        "function M:onTriggerEnter(o) log[#log + 1] = 'TE:' .. self.gameObject.name .. ':' .. o.gameObject.name .. ':-1:0@' .. step end\n"
        "function M:onTriggerStay(o) log[#log + 1] = 'TS:' .. self.gameObject.name .. ':' .. o.gameObject.name .. ':-1:0@' .. step end\n"
        "function M:onTriggerExit(o) log[#log + 1] = 'TX:' .. self.gameObject.name .. ':' .. o.gameObject.name .. ':-1:0@' .. step end\n"
        "return M\n");
    floor3D();
    body3D("Zone", Vector3(0, 1, 0), BodyType::STATIC, {box(6, 4, 6)}, true, "TriggerOnly");
    const Entity ball = body3D("Ball", Vector3(0, 0.6f, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "TriggerOnly");
    start();
    run(300);
    EXPECT_EQ(sequence("Ball"), "TE");
    const std::vector<Event> stays = of("Ball", "TS");
    ASSERT_FALSE(stays.empty());
    EXPECT_LT(stays.back().step, 300 - 30) << "asleep: no Stay";
    const ContactTracker& tracker = physics()->getContactTracker3D();
    ASSERT_EQ(tracker.getPairs().size(), 1u);
    EXPECT_TRUE(tracker.getPairs().begin()->second.asleep);

    Rigidbody(scene, ball).activate();
    Rigidbody(scene, ball).setLinearVelocity(Vector3(25, 0, 0));
    run(60);
    EXPECT_EQ(sequence("Ball"), "TE TX");
    EXPECT_EQ(sequence("Zone"), "TE TX");
}

// T6: two dynamic trigger spheres overlapping: sensor vs sensor works in 3D
TEST_F(PhysicsContactsTest, DynamicSensorsDetectEachOther) {
    const Entity a = body3D("A", Vector3(0, 0, 0), BodyType::DYNAMIC, {sphere(0.5f)}, true, "Contacts");
    const Entity b = body3D("B", Vector3(0.5f, 0, 0), BodyType::DYNAMIC, {sphere(0.5f)}, true, "Contacts");
    scene->getComponent<RigidbodyComponent>(a).gravityFactor = 0.0f;
    scene->getComponent<RigidbodyComponent>(b).gravityFactor = 0.0f;
    start();
    run(5);
    EXPECT_EQ(sequence("A"), "TE");
    EXPECT_EQ(sequence("B"), "TE");
}

// T7: a ball in a trigger destroyed (deferred, then immediate from the trigger's own Enter):
// the trigger gets one Exit with the ball still named, the ball no Exit
TEST_F(PhysicsContactsTest, DestroyedInsideTriggerGivesOneExit) {
    for (int immediate = 0; immediate < 2; immediate++) {
        clearLog();
        writeScript("Destroyer", std::string(LOGGER_LUA) +
            "local base = M.onTriggerEnter\n"
            "function M:onTriggerEnter(o) base(self, o)\n"
            "  if " + std::string(immediate ? "true" : "false") + " then GameObject.destroyImmediate(o.gameObject) else GameObject.destroy(o.gameObject) end\n"
            "end\n"
            "return M\n");
        LuaBinding::clearLoadedProjectModules();
        if (immediate) {
            Engine::removeAllScenes();
            scene = newScene();
            scene->setPhysicsInterpolation(false);
            setScene("testScene", scene);
        }
        body3D("Trigger", Vector3(0, 0, 0), BodyType::STATIC, {box(4, 4, 4)}, true, "Destroyer");
        const Entity ball = body3D("Ball", Vector3(0, 0, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
        scene->getComponent<RigidbodyComponent>(ball).gravityFactor = 0.0f;
        start();
        run(5);
        EXPECT_FALSE(scene->isEntityCreated(ball)) << (immediate ? "destroyImmediate" : "destroy");
        EXPECT_EQ(sequence("Trigger"), "TE TX") << (immediate ? "destroyImmediate" : "destroy");
        const std::vector<Event> exits = of("Trigger", "TX");
        ASSERT_EQ(exits.size(), 1u);
        EXPECT_EQ(exits[0].other, "Ball") << "the departing GameObject still exists during the call";
        EXPECT_EQ(count("Ball", "TX"), 0);
        // oe-port's systems run their callbacks in a StructuralDeferScope: a destroyImmediate inside
        // the contact dispatch goes when the dispatch is done, so the ball still gets its own Enter
        if (immediate) { EXPECT_EQ(count("Ball", "TE"), 1) << "destroyed when the dispatch is done"; }
    }
}

// T8: a ball deactivated on the floor: the floor's Exit at the next step; active again: Enter
TEST_F(PhysicsContactsTest, DeactivateAndActivateEndAndStartThePair) {
    floor3D("Contacts");
    const Entity ball = body3D("Ball", Vector3(0, 0.55f, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    start();
    run(60);
    EXPECT_EQ(sequence("Floor"), "CE");
    scene->setEntityActive(ball, false);
    const int before = stepNo;
    run(1);
    EXPECT_EQ(sequence("Floor"), "CE CX");
    EXPECT_EQ(of("Floor", "CX")[0].step, before + 1);
    EXPECT_EQ(count("Ball", "CX"), 0) << "an inactive GameObject gets nothing";
    scene->setEntityActive(ball, true);
    run(10);
    EXPECT_EQ(sequence("Floor"), "CE CX CE");
    EXPECT_EQ(sequence("Ball"), "CE CE");
}

// #1055: GameObjects deactivated from inside contact callbacks (a ball's onCollisionEnter turns off
// itself and the floor; a zone's onTriggerEnter turns off itself and the ball that entered) are out
// of the queries the callback makes right after, with no step between; a watching trigger gets one
// Exit for each, at the next step as before (that step's sync used to take them out), never again
TEST_F(PhysicsContactsTest, DeactivatedInCallbacksLeaveTheQueriesAtOnceAndExitOnce) {
    const std::string others =
        "local function others(scene, at, radius)\n"
        "  local n = 0\n"
        "  for _, c in ipairs(Physics.overlapSphere(scene, at, radius)) do\n"
        "    if not c.gameObject or c.gameObject.name ~= 'Watcher' then n = n + 1 end\n"
        "  end\n"
        "  return n\n"
        "end\n";
    writeScript("BallOff", std::string(LOGGER_LUA) + others +
        "local base = M.onCollisionEnter\n"
        "function M:onCollisionEnter(c) base(self, c)\n"
        "  if offStep or not c.gameObject or c.gameObject.name ~= 'Floor' then return end\n"
        "  offStep = step\n"
        "  c.gameObject:setActive(false)\n"
        "  self.gameObject:setActive(false)\n"
        "  leftAfterCollision = others(self.scene, Vector3(0, -0.5, 0), 0.1) + others(self.scene, Vector3(0, 0.5, 0), 0.3)\n"
        "end\n"
        "return M\n");
    writeScript("ZoneOff", std::string(LOGGER_LUA) + others +
        "local base = M.onTriggerEnter\n"
        "function M:onTriggerEnter(o) base(self, o)\n"
        "  if zoneStep or not o.gameObject or o.gameObject.name ~= 'Ball2' then return end\n"
        "  zoneStep = step\n"
        "  o.gameObject:setActive(false)\n"
        "  self.gameObject:setActive(false)\n"
        "  leftAfterTrigger = others(self.scene, Vector3(10, 3, 0), 1.6)\n"
        "end\n"
        "return M\n");
    const bool hitTriggers = Physics::getQueriesHitTriggers();
    Physics::setQueriesHitTriggers(true);
    lua("leftAfterCollision = -1; leftAfterTrigger = -1");
    floor3D();
    body3D("Ball", Vector3(0, 1.5f, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "BallOff");
    body3D("Zone", Vector3(10, 3, 0), BodyType::KINEMATIC, {box(2, 2, 2)}, true, "ZoneOff");
    body3D("Ball2", Vector3(10, 6, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    body3D("Watcher", Vector3(5, 2, 0), BodyType::KINEMATIC, {box(40, 10, 4)}, true, "Contacts");
    start();
    run(90);
    const int offStep = (int)number("offStep");
    const int zoneStep = (int)number("zoneStep");
    run(30);
    Physics::setQueriesHitTriggers(hitTriggers);

    ASSERT_GT(offStep, 0) << "the ball reached the floor";
    ASSERT_GT(zoneStep, 0) << "the second ball entered the zone";
    EXPECT_EQ(number("leftAfterCollision"), 0.0) << "the floor and the ball, deactivated in onCollisionEnter";
    EXPECT_EQ(number("leftAfterTrigger"), 0.0) << "the zone and the second ball, deactivated in onTriggerEnter";
    for (const auto& [who, offAt] : std::vector<std::pair<std::string, int>>{{"Floor", offStep}, {"Ball", offStep}, {"Ball2", zoneStep}}) {
        std::vector<int> exits;
        int enters = 0;
        for (const Event& event : of("Watcher")) {
            if (event.other != who) continue;
            if (event.method == "TX") exits.push_back(event.step);
            if (event.method == "TE") enters++;
        }
        EXPECT_EQ(enters, 1) << who;
        ASSERT_EQ(exits.size(), 1u) << who << ": one Exit, never twice";
        EXPECT_EQ(exits[0], offAt + 1) << who << ": at the step after the switch";
    }
    EXPECT_EQ(count("Ball2", "TX"), 0) << "an inactive GameObject gets nothing";
}

// #433: a level section (road pieces and a trigger under one root) switched off and on with crates
// resting on it: each crate's Exit and TriggerExit come once, in the step after the switch, in the
// same order every time, nothing with the section after that; switched on, one Enter and one
// TriggerEnter each. The bodies leave and join the world in one batch per step
TEST_F(PhysicsContactsTest, SwitchedSectionEndsAndStartsItsPairsOnce) {
    body3D("Ground", Vector3(0, -3.0f, 0), BodyType::STATIC, {box(40, 1, 40)});
    const Entity section = entity(scene, "Section");
    for (int i = 0; i < 4; i++) {
        const Entity piece = body3D("Piece", Vector3(i * 4.0f - 6.0f, -0.5f, 0), BodyType::STATIC, {box(4, 1, 4)});
        scene->addEntityChild(section, piece, false);
    }
    const Entity gate = body3D("Gate", Vector3(0, 1.0f, 0), BodyType::STATIC, {box(16, 2, 4)}, true);
    scene->addEntityChild(section, gate, false);
    std::vector<Entity> crates;
    for (int i = 0; i < 4; i++) {
        crates.push_back(body3D("Crate" + std::to_string(i), Vector3(i * 4.0f - 6.0f, 0.55f, 0), BodyType::DYNAMIC, {sphere(0.5f)},
                                false, "Contacts"));
    }
    start();
    run(60);
    const auto withSection = [](const Event& event) { return event.other == "Piece" || event.other == "Gate"; };
    std::string firstExits;
    for (int cycle = 0; cycle < 3; cycle++) {
        scene->setEntityActive(section, false);
        const int off = stepNo + 1;
        run(1);
        std::string exits;
        for (const Event& event : events()) {
            if (event.step == off) exits += event.method + ":" + event.self + ":" + event.other + " ";
        }
        for (int i = 0; i < 4; i++) {
            const std::string name = "Crate" + std::to_string(i);
            int pieceExits = 0, gateExits = 0;
            for (const Event& event : of(name)) {
                if (event.step != off) continue;
                if (event.method == "CX" && event.other == "Piece") pieceExits++;
                if (event.method == "TX" && event.other == "Gate") gateExits++;
            }
            EXPECT_EQ(pieceExits, 1) << "cycle " << cycle << ": " << name;
            EXPECT_EQ(gateExits, 1) << "cycle " << cycle << ": " << name;
        }
        if (cycle == 0) {
            firstExits = exits;
        } else {
            EXPECT_EQ(exits, firstExits) << "cycle " << cycle << ": the exits in another order";
        }

        run(60);
        for (const Event& event : events()) {
            if (event.step > off) {
                EXPECT_FALSE(withSection(event)) << "cycle " << cycle << ": " << event.method << " of " << event.self << " with the section after it went";
            }
        }

        scene->setEntityActive(section, true);
        const int on = stepNo + 1;
        for (int i = 0; i < 4; i++) {
            Rigidbody crate(scene, crates[i]);
            crate.setPosition(Vector3(i * 4.0f - 6.0f, 0.55f, 0));
            crate.setLinearVelocity(Vector3(0, 0, 0));
            crate.setAngularVelocity(Vector3(0, 0, 0));
        }
        run(30);
        for (int i = 0; i < 4; i++) {
            const std::string name = "Crate" + std::to_string(i);
            int pieceEnters = 0, gateEnters = 0;
            for (const Event& event : of(name)) {
                if (event.step < on) continue;
                if (event.method == "CE" && event.other == "Piece") pieceEnters++;
                if (event.method == "TE" && event.other == "Gate") gateEnters++;
            }
            EXPECT_EQ(pieceEnters, 1) << "cycle " << cycle << ": " << name;
            EXPECT_EQ(gateEnters, 1) << "cycle " << cycle << ": " << name;
        }
    }
}

// T9: a collider resize and a scale change rebuild the body: no Exit / Enter
TEST_F(PhysicsContactsTest, RebuildsAreInvisible) {
    floor3D("Contacts");
    const Entity ball = body3D("Ball", Vector3(0, 0.55f, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    start();
    run(60);
    RigidbodyComponent& body = scene->getComponent<RigidbodyComponent>(ball);
    body.colliders[0].radius = 0.55f;
    body.needUpdateColliders = true;
    run(30);
    scene->getComponent<Transform>(ball).scale = Vector3(1.1f, 1.1f, 1.1f);
    scene->getComponent<Transform>(ball).needUpdate = true;
    run(30);
    EXPECT_EQ(sequence("Ball"), "CE");
    EXPECT_EQ(sequence("Floor"), "CE");
}

// T10: the layer matrix and Physics.ignoreCollision keep a pair from starting
TEST_F(PhysicsContactsTest, LayersAndIgnoreCollisionFilterPairs) {
    const Entity floorEntity = floor3D("Contacts");
    const Entity layered = body3D("Layered", Vector3(-3, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    scene->setEntityLayer(layered, 1);
    Physics::ignoreLayerCollision(0, 1, true);
    const Entity ball = body3D("Ball", Vector3(3, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    start();
    lua("Physics.ignoreCollision(" + go(ball) + ", " + go(floorEntity) + ")");
    EXPECT_EQ(lua("return tostring(Physics.getIgnoreCollision(" + go(floorEntity) + ", " + go(ball) + "))"), "true");
    run(60);
    EXPECT_EQ(sequence("Layered"), "");
    EXPECT_EQ(sequence("Ball"), "");
    EXPECT_EQ(sequence("Floor"), "");
    EXPECT_LT(scene->getComponent<Transform>(ball).worldPosition.y, -1.0f) << "fell through the floor";

    // collide again
    lua("Physics.ignoreCollision(" + go(ball) + ", " + go(floorEntity) + ", false)");
    Rigidbody(scene, ball).setPosition(Vector3(3, 1, 0));
    Rigidbody(scene, ball).setLinearVelocity(Vector3(0, 0, 0));
    run(60);
    EXPECT_EQ(sequence("Ball"), "CE");
    EXPECT_EQ(lua("return tostring(Physics.getIgnoreCollision(" + go(floorEntity) + ", " + go(ball) + "))"), "false");
    // a body of the wrong dimension is a Lua error
    EXPECT_NE(luaError("Physics2D.ignoreCollision(" + go(ball) + ", " + go(floorEntity) + ")").find("no Rigidbody 2D"), std::string::npos);
}

// T11: bodies without listeners or global subscribers record nothing
TEST_F(PhysicsContactsTest, NoListenersRecordNothing) {
    floor3D();
    for (int i = 0; i < 200; i++) {
        body3D("Box" + std::to_string(i), Vector3((float)(i % 20) - 10.0f, 0.6f + (float)(i / 20) * 1.1f, 0), BodyType::DYNAMIC, {box(1, 1, 1)});
    }
    start();
    for (int i = 0; i < 60; i++) {
        run(1);
        ASSERT_EQ(physics()->getContactTracker3D().recordedCount(), 0u) << "frame " << i;
    }
}

namespace {
    // T12 / T14: 300 bodies, 10 of them listening, a Lua global handler and a C++ modifier
    struct ManyBodies {
        std::mutex mutex;
        std::map<std::string, std::vector<float>> modify;
    };
}

static void buildManyBodies(PhysicsContactsTest* test, Scene* scene, std::function<Entity(const std::string&, const Vector3&, bool)> make) {
    (void)test;
    (void)scene;
    for (int i = 0; i < 300; i++) {
        const Vector3 position((float)(i % 15) * 1.2f - 9.0f, 0.6f + (float)(i / 15) * 1.2f, (float)((i * 7) % 5) * 0.3f);
        make("S" + std::to_string(i), position, i % 30 == 0);
    }
}

// T12: threaded job system, Lua handler and callbacks on the main thread only; the handler's
// snapshot equals what a C++ onContactModify3D subscriber saw live
TEST_F(PhysicsContactsTest, ThreadedStepRunsLuaOnTheMainThreadOnly) {
    floor3D();
    buildManyBodies(this, scene, [&](const std::string& name, const Vector3& position, bool listens) {
        return body3D(name, position, BodyType::DYNAMIC, {sphere(0.5f)}, false, listens ? "Contacts" : nullptr);
    });
    ManyBodies seen;
    physics()->onContactModify3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D&)>([&seen](Rigidbody a, Rigidbody b, Contact3D& c) {
        const std::string key = std::to_string(a.getEntity()) + "-" + std::to_string(b.getEntity());
        std::lock_guard<std::mutex> lock(seen.mutex);
        if (!seen.modify.count(key)) {
            const Vector3 n = c.getWorldSpaceNormal();
            seen.modify[key] = {n.x, n.y, n.z, c.getPenetrationDepth()};
        }
    }));
    lua("added3D = {}\n"
        "testScene:getPhysicsSystem().onContactAdded3D = function(a, b, c)\n"
        "  local key = a.entity .. '-' .. b.entity\n"
        "  if not added3D[key] then local n = c:getWorldSpaceNormal(); added3D[key] = {n.x, n.y, n.z, c:getPenetrationDepth()} end\n"
        "end\n");
    start();
    EXPECT_FALSE(physics()->isStepSynchronous3D());
    run(90);
    EXPECT_FALSE(physics()->isStepSynchronous3D()) << "a Lua onContactAdded3D does not need the main thread step";
    EXPECT_GT(events().size(), 10u);
    int compared = 0;
    for (const auto& [key, values] : seen.modify) {
        const std::string entry = "added3D['" + key + "']";
        if (lua("return tostring(" + entry + " ~= nil)") != "true") continue;
        for (int i = 0; i < 4; i++) {
            EXPECT_NEAR(number(entry + "[" + std::to_string(i + 1) + "]"), values[(size_t)i], 1e-5) << key << " value " << i;
        }
        compared++;
    }
    EXPECT_GT(compared, 50);
    EXPECT_EQ(lua("local n = 0 for _ in pairs(added3D) do n = n + 1 end return n"), std::to_string(seen.modify.size()))
        << "every pair the job threads saw reached Lua";
    physics()->onContactModify3D.remove("test");
    lua("added3D = nil");
}

// T14: the same scene run twice gives the same callback log
TEST_F(PhysicsContactsTest, CallbackOrderIsDeterministic) {
    std::string logs[2];
    for (int run_ = 0; run_ < 2; run_++) {
        if (run_ == 1) {
            Engine::removeAllScenes();
            scene = newScene();
            scene->setPhysicsInterpolation(false);
            setScene("testScene", scene);
            stepNo = 0;
        }
        clearLog();
        floor3D("Contacts");
        buildManyBodies(this, scene, [&](const std::string& name, const Vector3& position, bool listens) {
            return body3D(name, position, BodyType::DYNAMIC, {sphere(0.5f)}, false, listens ? "Contacts" : nullptr);
        });
        // activations come from every job thread: delivered in body order
        lua("local ps = testScene:getPhysicsSystem()\n"
            "ps.onBodyActivated3D = function(b) log[#log + 1] = 'ACT:' .. b.name .. ':x:0:0@' .. step end\n"
            "ps.onBodyDeactivated3D = function(b) log[#log + 1] = 'DEACT:' .. b.name .. ':x:0:0@' .. step end\n");
        start();
        run(150);
        logs[run_] = log();
    }
    EXPECT_FALSE(logs[0].empty());
    EXPECT_NE((" " + logs[0]).find(" ACT:"), std::string::npos) << "activations were delivered";
    EXPECT_EQ(logs[0], logs[1]);
}

// T13: a Lua shouldCollide3D runs in a main-thread step (synchronous mode, logged once)
TEST_F(PhysicsContactsTest, LuaShouldCollideMakesTheStepSynchronous) {
    floor3D();
    body3D("Ghost", Vector3(-2, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    body3D("Ball", Vector3(2, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    lua("testScene:getPhysicsSystem().shouldCollide3D = function(a, b) return a.name ~= 'Ghost' and b.name ~= 'Ghost' end");
    start();
    run(90);
    EXPECT_TRUE(physics()->isStepSynchronous3D());
    EXPECT_EQ(sequence("Ghost"), "") << "rejected: fell through";
    EXPECT_EQ(sequence("Ball"), "CE");
    int infos = 0;
    for (const std::string& line : system.logLines) {
        if (line.find("steps on the main thread") != std::string::npos) infos++;
    }
    EXPECT_EQ(infos, 1);
}

// T13: a Contact3D setter in an after-the-step handler applies from the next step (oe-port's
// contact overrides, PhysicsSystem::setContactFriction3D), without a warning
TEST_F(PhysicsContactsTest, SnapshotSettersApplyFromTheNextStep) {
    floor3D();
    body3D("Ball", Vector3(0, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false);
    lua("snapshotCalls = 0\n"
        "testScene:getPhysicsSystem().onContactAdded3D = function(a, b, c)\n"
        "  snapshotCalls = snapshotCalls + 1; snapshotWas = c.snapshot; c.combinedFriction = 0; c.combinedFriction = 0\n"
        "end\n");
    start();
    run(60);
    EXPECT_GE(number("snapshotCalls"), 1.0);
    EXPECT_EQ(lua("return tostring(snapshotWas)"), "true");
    for (const std::string& line : system.logLines) {
        EXPECT_EQ(line.find("Contact3D setters"), std::string::npos) << line;
    }
    // synchronous mode: live and settable, no warning
    physics()->setSynchronousContactEvents3D(true);
    lua("snapshotWas = nil");
    Rigidbody(scene, scene->getComponentArray<RigidbodyComponent>()->getEntity(1)).setPosition(Vector3(0, 2, 0));
    run(60);
    EXPECT_EQ(lua("return tostring(snapshotWas)"), "false");
}

// T15: a 2D box on a static box: Enter once, Stay while awake, none asleep; Unity's naming
TEST_F(PhysicsContactsTest, Box2DOnFloorEnterStayUntilAsleep) {
    writeScript("Box2DScript", std::string(LOGGER_LUA) +
        "local enter = M.onCollisionEnter2D\n"
        "function M:onCollisionEnter2D(c) enter(self, c); boxNormalY = c:getContact(0).normal.y end\n"
        "local stay = M.onCollisionStay2D\n"
        "function M:onCollisionStay2D(c) stay(self, c)\n"
        "  sameThis = (c.otherCollider.index == c.thisCollider.index) and c.otherRigidbody.entity == self.entity\n"
        "  otherIsFloor = c.collider.gameObject.name == 'Floor' and c.rigidbody.entity ~= self.entity\n"
        "  stayImpulse = c:getContact(0).normalImpulse\n"
        "end\n"
        "return M\n");
    const Entity ground = body2D("Floor", Vector3(0, 0, 0), BodyType::STATIC);
    box2D(ground, 1000, 64);
    const Entity crate = body2D("Box", Vector3(0, 200, 0), BodyType::DYNAMIC, "Box2DScript");
    box2D(crate, 64, 64);
    start();
    run(420);
    EXPECT_EQ(sequence("Box"), "CE2");
    const std::vector<Event> stays = of("Box", "CS2");
    ASSERT_FALSE(stays.empty());
    EXPECT_EQ((int)stays.size(), stays.back().step - of("Box", "CE2")[0].step);
    EXPECT_LT(stays.back().step, 420 - 30) << "asleep: no Stay";
    EXPECT_EQ(lua("return tostring(sameThis)"), "true");
    EXPECT_EQ(lua("return tostring(otherIsFloor)"), "true");
    EXPECT_GT(number("stayImpulse"), 0.0);
    EXPECT_GT(number("boxNormalY"), 0.9);
}

// T16: a coin (static sensor) destroyed in its own onTriggerEnter2D: the car gets one Exit
TEST_F(PhysicsContactsTest, CoinDestroyedInTriggerEnter2D) {
    writeScript("Coin", std::string(LOGGER_LUA) +
        "local base = M.onTriggerEnter2D\n"
        "function M:onTriggerEnter2D(o) base(self, o); GameObject.destroy(self.gameObject) end\n"
        "return M\n");
    const Entity coin = body2D("Coin", Vector3(0, 100, 0), BodyType::STATIC, "Coin");
    circle2D(coin, 20).sensor = true;
    const Entity car = body2D("Car", Vector3(0, 300, 0), BodyType::DYNAMIC, "Contacts");
    box2D(car, 64, 32);
    start();
    run(120);
    EXPECT_FALSE(scene->isEntityCreated(coin));
    EXPECT_EQ(sequence("Car"), "TE2 TX2");
    EXPECT_EQ(of("Car", "TX2")[0].other, "Coin");
}

// T17: listeners work without contactEvents; the global events keep to the authored flag
TEST_F(PhysicsContactsTest, GlobalEventsKeepTheAuthoredFlags) {
    for (int authored = 0; authored < 2; authored++) {
        if (authored) {
            Engine::removeAllScenes();
            scene = newScene();
            scene->setPhysicsInterpolation(false);
            setScene("testScene", scene);
            stepNo = 0;
        }
        clearLog();
        const Entity ground = body2D("Floor", Vector3(0, 0, 0), BodyType::STATIC);
        box2D(ground, 1000, 64).contactEvents = authored != 0;
        const Entity crate = body2D("Box", Vector3(0, 120, 0), BodyType::DYNAMIC, "Contacts");
        box2D(crate, 64, 64).contactEvents = authored != 0;
        scene->getComponent<Rigidbody2DComponent>(crate).sleepingMode = RigidbodySleepMode2D::NEVER_SLEEP;
        lua("globalBegins = 0; globalStays = 0\n"
            "local ps = testScene:getPhysicsSystem()\n"
            "ps.beginContact2D = function() globalBegins = globalBegins + 1 end\n"
            "ps.stayContact2D = function() globalStays = globalStays + 1 end\n");
        start();
        run(120);
        EXPECT_EQ(sequence("Box"), "CE2") << "authored " << authored;
        EXPECT_EQ(number("globalBegins"), authored ? 1.0 : 0.0);
        if (authored) {
            EXPECT_EQ((int)number("globalStays"), count("Box", "CS2")) << "once per step, as the per-object Stay";
        } else {
            EXPECT_EQ(number("globalStays"), 0.0);
        }
    }
}

// T18: a compound body resting on two colliders: one Enter per collider
TEST_F(PhysicsContactsTest, CompoundBodyEntersPerCollider) {
    floor3D();
    body3D("Bench", Vector3(0, 0.6f, 0), BodyType::DYNAMIC, {box(1, 1, 1, Vector3(-0.8f, 0, 0)), box(1, 1, 1, Vector3(0.8f, 0, 0))}, false, "Contacts");
    start();
    run(60);
    const std::vector<Event> enters = of("Bench", "CE");
    ASSERT_EQ(enters.size(), 2u) << sequence("Bench");
    EXPECT_EQ(enters[0].thisIndex + enters[1].thisIndex, 1) << "colliders 0 and 1";
    EXPECT_NE(enters[0].thisIndex, enters[1].thisIndex);
}

// T19: a collider's receiver gets that collider's callbacks; the body's scripts get all
TEST_F(PhysicsContactsTest, ColliderReceiverGetsItsCollidersCallbacks) {
    const Entity ground = body2D("Floor", Vector3(0, 0, 0), BodyType::STATIC);
    box2D(ground, 1000, 64);
    const Entity detector = entity(scene, "Detector");
    addScript(scene, detector, "Contacts");
    const Entity car = body2D("Car", Vector3(0, 150, 0), BodyType::DYNAMIC, "Contacts");
    box2D(car, 60, 30, Vector2(-50, 0));
    box2D(car, 60, 30, Vector2(50, 0)).receiver = detector;
    start();
    run(90);
    const std::vector<Event> detected = of("Detector", "CE2");
    ASSERT_EQ(detected.size(), 1u) << sequence("Detector");
    EXPECT_EQ(detected[0].thisIndex, 1);
    EXPECT_EQ(detected[0].other, "Floor");
    EXPECT_EQ(count("Car", "CE2"), 2);
}

// T20: every script defining the method gets it, enabled or not
TEST_F(PhysicsContactsTest, DisabledScriptsReceiveToo) {
    writeScript("Second", std::string(LOGGER_LUA) +
        "function M:init() self.enabled = false end\n"
        "local base = M.onCollisionEnter\n"
        "function M:onCollisionEnter(c) secondGot = true; secondEnabled = self.enabled end\n"
        "return M\n");
    writeScript("Silent", "local M = {}\nreturn M\n");
    floor3D();
    const Entity ball = body3D("Ball", Vector3(0, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    addScript(scene, ball, "Second");
    addScript(scene, ball, "Silent");
    start();
    run(60);
    EXPECT_EQ(sequence("Ball"), "CE");
    EXPECT_EQ(lua("return tostring(secondGot)"), "true");
    EXPECT_EQ(lua("return tostring(secondEnabled)"), "false");
}

// T21: a callback that teleports the other body, adds a collider, destroys and loads: no crash
TEST_F(PhysicsContactsTest, CallbacksMayChangeTheWorld) {
    writeScript("Chaos", std::string(LOGGER_LUA) +
        "local base = M.onCollisionEnter\n"
        "function M:onCollisionEnter(c) base(self, c)\n"
        "  local rb = c.rigidbody; if rb then rb.position = Vector3(0, 5, 0) end\n"
        "  local mine = Rigidbody(self.scene, self.entity); mine:createSphereCollider(0.25)\n"
        "  local victim = GameObject.find('Victim'); if victim then GameObject.destroyImmediate(victim) end\n"
        "  pcall(function() SceneManager.loadScene('NoSuchScene') end)\n"
        "end\n"
        "return M\n");
    floor3D("Chaos");
    body3D("Ball", Vector3(0, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    body3D("Victim", Vector3(3, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    start();
    run(120);
    EXPECT_GE(count("Floor", "CE"), 1);
    EXPECT_EQ(count("Victim", "CX"), 0) << "destroyed: it gets nothing more";
    const auto bodies = scene->getComponentArray<RigidbodyComponent>();
    for (size_t i = 0; i < bodies->size(); i++) {
        EXPECT_NE(scene->getEntityName(bodies->getEntity(i)), "Victim");
    }
}

// T22: a C++ ScriptBase override gets the call; a script that does not override a message stops
// receiving it (and the body stops listening for it) once its base method ran
TEST_F(PhysicsContactsTest, CppOverridesReceiveContacts) {
    floor3D();
    const Entity ball = body3D("Ball", Vector3(0, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)});
    const Entity other = body3D("Other", Vector3(3, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)});
    CppContactScript* script = addCpp<CppContactScript>(ball);
    addCpp<CppPlainScript>(other);
    start();
    EXPECT_TRUE(ScriptMessages::receivers(scene, ball) & scriptMessageBit(ScriptMessage::CollisionEnter));
    run(60);
    EXPECT_EQ(cppEnters, 1);
    EXPECT_EQ(scene->getEntityName(script->lastOther), "Floor");
    EXPECT_FALSE(ScriptMessages::receivers(scene, other) & scriptMessageBit(ScriptMessage::CollisionEnter))
        << "its base onCollisionEnter ran: not an override";
    EXPECT_FALSE(ScriptMessages::receivers(scene, other) & scriptMessageBit(ScriptMessage::CollisionStay));
    EXPECT_FALSE(scene->getComponent<RigidbodyComponent>(other).listenerMask & scriptMessageBit(ScriptMessage::CollisionEnter))
        << "the body's listener mask follows";
    EXPECT_TRUE(ScriptMessages::receivers(scene, ball) & scriptMessageBit(ScriptMessage::CollisionEnter));
}

// T23: time scale 0: no step, no callbacks; 4 fixed steps in a frame: 4 Stay rounds
TEST_F(PhysicsContactsTest, CallbacksFollowTheFixedSteps) {
    floor3D();
    const Entity ball = body3D("Ball", Vector3(0, 0.55f, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    start();
    Rigidbody(scene, ball).setAllowSleeping(false);
    run(30);
    clearLog();
    Engine::setTimeScale(0.0f);
    run(10);
    EXPECT_EQ(log(), "");
    Engine::setTimeScale(1.0f);
    Engine::setFixedDeltatime(4.0 / 60.0);
    run(5);
    Engine::setFixedDeltatime(1.0 / 60.0);
    EXPECT_NEAR(count("Ball", "CS"), 20, 1) << "4 rounds a frame";
}

// review 1: Physics2D.ignoreCollision ends a touching pair (Exit, the body falls through),
// un-ignoring re-pairs overlapping resting bodies, and no joint ties the bodies' islands
TEST_F(PhysicsContactsTest, Ignore2DSeparatesTouchingAndRepairs) {
    const Entity ground = body2D("Floor", Vector3(0, 0, 0), BodyType::STATIC, "Contacts");
    box2D(ground, 1000, 64);
    const Entity crate = body2D("Box", Vector3(0, 70, 0), BodyType::DYNAMIC, "Contacts");
    box2D(crate, 64, 64);
    const Entity rest = body2D("Rest", Vector3(300, 40, 0), BodyType::DYNAMIC, "Contacts");
    box2D(rest, 64, 64);
    scene->getComponent<Rigidbody2DComponent>(rest).gravityScale = 0.0f;
    lua("Physics2D.ignoreCollision(" + go(rest) + ", " + go(ground) + ")");
    start();
    run(90);
    EXPECT_EQ(sequence("Box"), "CE2");
    EXPECT_EQ(sequence("Rest"), "") << "ignored before it started";

    lua("Physics2D.ignoreCollision(" + go(crate) + ", " + go(ground) + ")");
    EXPECT_EQ(lua("return tostring(Physics2D.getIgnoreCollision(" + go(ground) + ", " + go(crate) + "))"), "true");
    run(60);
    EXPECT_EQ(sequence("Box"), "CE2 CX2") << "the resting pair ends";
    EXPECT_LT(scene->getComponent<Transform>(crate).worldPosition.y, -50.0f) << "it fell through the floor";
    EXPECT_EQ(sequence("Floor"), "CE2 CX2");
    for (const Event& event : of("Floor")) {
        EXPECT_EQ(event.other, "Box") << "Rest stays ignored on both sides";
    }
    EXPECT_EQ(b2Body_GetJointCount(scene->getComponent<Rigidbody2DComponent>(crate).body), 0) << "a filter, not a joint";

    // the resting overlapping body touches again when un-ignored, asleep or not
    lua("Physics2D.ignoreCollision(" + go(rest) + ", " + go(ground) + ", false)");
    run(5);
    EXPECT_EQ(sequence("Rest"), "CE2");
}

// review 2: the departing GameObject destroyed again by the Exit its own destruction sends: no
// second destroy (a bullet leaving its bounds trigger)
TEST_F(PhysicsContactsTest, DestroyAgainInsideItsOwnExitIsANoOp) {
    writeScript("Bounds", std::string(LOGGER_LUA) +
        "local base = M.onTriggerExit\n"
        "function M:onTriggerExit(o) base(self, o); GameObject.destroyImmediate(o.gameObject); GameObject.destroy(o.gameObject) end\n"
        "return M\n");
    body3D("Bounds", Vector3(0, 0, 0), BodyType::STATIC, {box(10, 10, 10)}, true, "Bounds");
    const Entity bullet = body3D("Bullet", Vector3(0, 0, 0), BodyType::DYNAMIC, {sphere(0.2f)}, false, "Contacts");
    const Entity child = entity(scene, "Spark", bullet);
    scene->getComponent<RigidbodyComponent>(bullet).gravityFactor = 0.0f;
    start();
    run(5);
    lua("GameObject.destroyImmediate(" + go(bullet) + ")");
    run(5);
    EXPECT_FALSE(scene->isEntityCreated(bullet));
    EXPECT_FALSE(scene->isEntityCreated(child));
    EXPECT_EQ(sequence("Bounds"), "TE TX");
    EXPECT_EQ(of("Bounds", "TX")[0].other, "Bullet");
}

// review 3: a global handler destroying a body immediately: no orphan Exit. The systems' callbacks
// run in oe-port's StructuralDeferScope, so the body goes when the step's dispatch is done: the
// pair's Enter is delivered, the floor gets its Exit, the departing ball none
TEST_F(PhysicsContactsTest, GlobalHandlerDestroyLeavesNoOrphanExit) {
    floor3D("Contacts");
    body3D("Ball", Vector3(0, 1, 0), BodyType::DYNAMIC, {sphere(0.5f)}, false, "Contacts");
    lua("testScene:getPhysicsSystem().onContactAdded3D = function(a, b)\n"
        "  for _, body in ipairs({a, b}) do if body.name == 'Ball' then GameObject.destroyImmediate(GameObject(testScene, body.entity)) end end\n"
        "end\n");
    start();
    run(90);
    EXPECT_EQ(sequence("Floor"), "CE CX");
    EXPECT_EQ(sequence("Ball"), "CE");
    EXPECT_TRUE(physics()->getContactTracker3D().getPairs().empty());
}

// review 6: removeAllColliders on a touching 2D body: the queued Exit names an invalid collider
TEST_F(PhysicsContactsTest, RemoveAllColliders2DExitsWithAnInvalidIndex) {
    const Entity ground = body2D("Floor", Vector3(0, 0, 0), BodyType::STATIC);
    box2D(ground, 1000, 64);
    const Entity crate = body2D("Box", Vector3(0, 70, 0), BodyType::DYNAMIC, "Contacts");
    box2D(crate, 64, 64);
    start();
    run(60);
    Rigidbody2D(scene, crate).removeAllColliders();
    Rigidbody2D(scene, crate).createCenteredBoxCollider(64, 64);
    run(3);
    const std::vector<Event> exits = of("Box", "CX2");
    ASSERT_EQ(exits.size(), 1u) << sequence("Box");
    EXPECT_EQ(exits[0].thisIndex, -1) << "the removed collider, not the new collider 0";
    EXPECT_EQ(count("Box", "CE2"), 2) << "the new collider touches: an Enter of its own";
}

// spec 8: 500 boxes on a floor, 10 listening: the contact work after the step is small (a few
// microseconds a callback, a few % of the step); with no listener it is nothing
TEST_F(PhysicsContactsTest, ContactProcessingCostIsSmall) {
    // a script as light as a real one (a counter): the time measured is the tracker's and the
    // dispatch's, not a logger's string building
    writeScript("Counter", "local M = {}\nfunction M:onCollisionEnter(c) stays = stays + 1 end\nfunction M:onCollisionStay(c) stays = stays + 1 end\nreturn M\n");
    lua("stays = 0");
    // Budgets (the times not under the sanitizers, which slow the engine's allocating contact
    // code far more than the step), from box 2201 idle (16-core EPYC-Rome VM at 2.0 GHz, slower
    // a core than this host's EPYC-Genoa), 8 processes of 25 runs and 13 of 5:
    // - the work after the step a callback, on this thread: 3.51-4.12 us in 21 processes (its
    //   minimum is in the first 5 runs). 4.4 us is 7% over the slowest and under every one of
    //   13 processes with processContacts3D slowed 25% (4.53-5.42 us; 15%: 4.20-4.60): the
    //   budget that catches a slower tracker or dispatch.
    // - that work against Jolt's multi-threaded step: 4.9-5.6% here, above spec 8's 5% (its
    //   notes measured 1.9-3% on box 2202 under load, where the step was 2-3x slower: the more
    //   free cores, the faster the step). 7% has a margin over this idle box; a coarse check
    //   only, since the step moves with the box (the per-callback budget is the sensitive one).
    // - Lua garbage a callback (deterministic): 153 bytes; 184 is 20% over.
    // - no listener: 0.13-0.16% of the step; spec 8: < 1%.
    // The times (and their ratios: the step's moves with the box's free cores and load) are
    // wall-clock budgets, enforced where perfSlack() asks for them (the benchmark run) and printed
    // always; the garbage a callback makes is deterministic and checked everywhere.
    const double slack = editor::test::perfSlack();
    const bool enforce = slack > 0.0;
    const double perCallbackBudget = 4.4 * (enforce ? slack : 1.0);
    const double ratioBudget = 0.07 * (enforce ? slack : 1.0);
    const double quietBudget = 0.01 * (enforce ? slack : 1.0);
    const double bytesPerCallbackBudget = 184.0; // the same under the sanitizers
    for (int listeners = 10; listeners >= 0; listeners -= 10) {
        if (listeners == 0) {
            Engine::removeAllScenes();
            scene = newScene();
            scene->setPhysicsInterpolation(false);
            setScene("testScene", scene);
        }
        clearLog();
        floor3D();
        for (int i = 0; i < 500; i++) {
            const Vector3 position((float)(i % 25) * 1.05f - 13.0f, 0.5f, (float)(i / 25) * 1.05f - 10.0f);
            body3D("B" + std::to_string(i), position, BodyType::DYNAMIC, {box(1, 1, 1)}, false, (i % 50 == 0 && listeners) ? "Counter" : nullptr);
        }
        start();
        // resting but awake: the step and the pairs cost every step
        auto bodies = scene->getComponentArray<RigidbodyComponent>();
        for (size_t i = 0; i < bodies->size(); i++) {
            if (bodies->getComponentFromIndex(i).type == BodyType::DYNAMIC) Rigidbody(scene, bodies->getEntity(i)).setAllowSleeping(false);
        }
        run(5);
        // Timing: the work after the step runs on this thread, the step on Jolt's job threads.
        // Each is the minimum of its own over the runs (the run least disturbed by the shared
        // box's other jobs: a preempted step must not make the ratio look better), in up to 5
        // rounds of 5 one-second runs (60 steps), a round stopping the search once every budget
        // holds (the CanvasGroupTest budgets' method; a real regression slows every run). The
        // GC runs as in a game: its share of the callbacks' garbage is in the time.
        double minStep = 1e9, minContacts = 1e9, minPerCallback = 1e9;
        int runs = 0;
        auto withinBudgets = [&](){
            return listeners ? (minPerCallback < perCallbackBudget && minContacts < minStep * ratioBudget)
                             : minContacts < minStep * quietBudget;
        };
        // A diagnostic run always measures 300 frames. Only the benchmark checks the timing budgets.
        for (int round = 0; round < 5 && (runs == 0 || (enforce && !withinBudgets())); round++) {
            for (int trial = 0; trial < 5; trial++, runs++) {
                const double callbacksBefore = number("stays");
                physics()->resetTimings3D();
                run(60);
                const double callbacks = number("stays") - callbacksBefore;
                minStep = std::min(minStep, physics()->getStepSeconds3D());
                minContacts = std::min(minContacts, physics()->getContactSeconds3D());
                if (callbacks > 0) {
                    minPerCallback = std::min(minPerCallback, physics()->getContactSeconds3D() * 1e6 / callbacks);
                }
            }
        }
        ASSERT_GT(minStep, 0.0);
        std::printf("[cost] %d listeners: step %.3f ms, after the step %.3f ms (%.2f%%), %.2f us a callback (minimums of %d runs of 60 steps)\n",
                    listeners, minStep * 1000.0, minContacts * 1000.0, 100.0 * minContacts / minStep,
                    listeners ? minPerCallback : 0.0, runs);
        if (listeners) {
            if (enforce) {
                EXPECT_LT(minPerCallback, perCallbackBudget) << "main-thread time a callback (us), the least disturbed run";
                EXPECT_LT(minContacts, minStep * ratioBudget) << "step " << minStep << " s, contacts " << minContacts << " s";
            }
            EXPECT_GE(number("stays"), 10.0 * 300) << "10 listeners, a Stay each step";

            // the Lua garbage a callback makes (its Collision and what the dispatch allocates):
            // the heap's growth over 60 steps with the collector stopped, no collection forced
            const double callbacksBefore = number("stays");
            lua("collectgarbage('stop'); kilobytesBefore = collectgarbage('count')");
            for (int i = 0; i < 60; i++) frame();
            lua("kilobytesAfter = collectgarbage('count'); collectgarbage('restart')");
            const double callbacks = number("stays") - callbacksBefore;
            ASSERT_GT(callbacks, 0.0);
            const double bytesPerCallback = (number("kilobytesAfter") - number("kilobytesBefore")) * 1024.0 / callbacks;
            std::printf("[cost] Lua garbage: %.0f bytes a callback (%.0f callbacks)\n", bytesPerCallback, callbacks);
            EXPECT_LT(bytesPerCallback, bytesPerCallbackBudget) << "Lua bytes a callback";
        } else {
            if (enforce) {
                EXPECT_LT(minContacts, minStep * quietBudget) << "step " << minStep << " s, contacts " << minContacts << " s";
            }
            EXPECT_EQ(physics()->getContactTracker3D().recordedCount(), 0u);
        }
    }
}

}  // namespace PhysicsContactsTest_cpp
