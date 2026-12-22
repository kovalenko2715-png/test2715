// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Random Variations on Animator states (docs/specs/skeleton-sharing-spring-bones-variations.md
// AC17-AC20): a seeded weighted pick that Avoid Repeat never repeats, a pick at each loop with
// Each Loop, exit times measured against the chosen clip, the Variation Parameter and the state
// info, no draw without variations, the file keys and the validator's findings.

#include <gtest/gtest.h>

#include "AnimatorTestUtil.h"

#include "animation/AnimatorAssetIO.h"
#include "object/Animator.h"
#include "script/LuaBinding.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <map>
#include <string>
#include <vector>

namespace AnimatorVariationsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::anim;
using namespace animatortest;

namespace {

    constexpr float kVariationsDt = 1.0f / 60.0f;

    StateVariationDef variation(const std::string& clip, float weight = 1.0f){
        StateVariationDef v;
        v.clip.path = clip;
        v.weight = weight;
        return v;
    }

    class AnimatorVariations : public ::testing::Test, public AnimatorFixture {
    protected:
        std::string a, b, c, longClip;

        void SetUp() override{
            a = clip("a", hold("Hips", Vector3(0, 0, 0)));
            b = clip("b", hold("Hips", Vector3(10, 0, 0)));
            c = clip("c", hold("Hips", Vector3(-10, 0, 0)));
            longClip = clip("long", hold("Hips", Vector3(0, 0, 10), ClipWrapMode::Loop, 3.0f));
        }

        int files = 0;

        void start(const ControllerDef& def){
            animator(controllerFile("controller" + std::to_string(files++), def));
            step(0.0);
            ASSERT_TRUE(instance().bound);
        }

        // enters `state` again from "Other" (an entry, not a seek) and returns the pick
        int enter(const std::string& state){
            instance().play("Other", 0, 0.0f);
            instance().play(state, 0, 0.0f);
            return instance().currentState(0).variation;
        }
    };

}

TEST_F(AnimatorVariations, PicksAreSeededAndWeighted){
    StateDef idle = state("Idle", "");
    idle.variations = {variation(a, 1.0f), variation(b, 3.0f)};
    idle.avoidRepeat = false;
    start(controller({}, {idle, state("Other", c)}));
    instance().setRandomSeed(1234);
    std::map<int, int> counts;
    for (int i = 0; i < 1000; i++) counts[enter("Idle")]++;
    EXPECT_EQ(counts.count(-1), 0u);
    EXPECT_NEAR(counts[0], 250, 30) << "weight 1 of 4";
    EXPECT_NEAR(counts[1], 750, 30) << "weight 3 of 4";

    // the same seed replays the same picks
    std::vector<int> first, second;
    instance().setRandomSeed(42);
    for (int i = 0; i < 50; i++) first.push_back(enter("Idle"));
    instance().setRandomSeed(42);
    for (int i = 0; i < 50; i++) second.push_back(enter("Idle"));
    EXPECT_EQ(first, second);
    instance().setRandomSeed(43);
    std::vector<int> other;
    for (int i = 0; i < 50; i++) other.push_back(enter("Idle"));
    EXPECT_NE(first, other) << "another seed, other picks";
}

TEST_F(AnimatorVariations, AvoidRepeatNeverRepeats){
    StateDef idle = state("Idle", "");
    idle.variations = {variation(a), variation(b), variation(c, 0.0f), variation(longClip)};
    start(controller({}, {idle, state("Other", c)}));
    instance().setRandomSeed(7);
    int last = enter("Idle");
    std::map<int, int> counts;
    for (int i = 0; i < 300; i++){
        const int picked = enter("Idle");
        EXPECT_NE(picked, last) << i;
        EXPECT_NE(picked, 2) << "weight 0 is never picked";
        counts[picked]++;
        last = picked;
    }
    EXPECT_GT(counts[0], 0);
    EXPECT_GT(counts[1], 0);
    EXPECT_GT(counts[3], 0);

    // one playable clip repeats: there is nothing else
    StateDef single = state("Idle", "");
    single.variations = {variation(a), variation(b, 0.0f)};
    start(controller({}, {single, state("Other", c)}));
    for (int i = 0; i < 5; i++) EXPECT_EQ(enter("Idle"), 0);
}

TEST_F(AnimatorVariations, EachLoopRepicks){
    StateDef idle = state("Idle", "");
    idle.variations = {variation(a), variation(longClip)};
    idle.pickOn = VariationPickOn::EachLoop;
    start(controller({}, {idle}));
    const int first = instance().currentState(0).variation;
    ASSERT_GE(first, 0);
    const float firstLength = instance().currentState(0).length;
    int changes = 0;
    int previous = first;
    float previousTime = instance().currentState(0).normalizedTime;
    for (int i = 0; i < 60 * 10; i++){
        step(kVariationsDt);
        const AnimatorInstance::StateInfo info = instance().currentState(0);
        if (info.variation != previous){
            changes++;
            EXPECT_EQ(std::floor(info.normalizedTime), std::floor(previousTime) + 1.0f) << "the pick happens as a cycle ends";
            EXPECT_LT(info.normalizedTime - std::floor(info.normalizedTime), 0.05f) << "the seconds past the loop carry over";
            previous = info.variation;
        }
        previousTime = info.normalizedTime;
    }
    // Avoid Repeat with two clips alternates: 1 s and 3 s cycles over 10 s
    EXPECT_GE(changes, 4);
    EXPECT_GT(firstLength, 0.0f);

    // State Enter keeps the clip over loops
    StateDef enterOnly = state("Idle", "");
    enterOnly.variations = {variation(a), variation(b)};
    start(controller({}, {enterOnly}));
    const int kept = instance().currentState(0).variation;
    step(kVariationsDt, 60 * 3);
    EXPECT_EQ(instance().currentState(0).variation, kept);
}

// R44 (review F2): at an Each Loop pick the old clip's tail plays out (its last events fire, its
// root motion moves) and the new clip starts from 0: no end event or root motion of a part that
// never played. Clips of 1 s and 3 s, both 1 m/s forward, an event just before each end
TEST_F(AnimatorVariations, EachLoopPickPlaysTheTailAndStartsTheNewClip){
    ClipData shortData;
    shortData.wrap = ClipWrapMode::Loop;
    shortData.tracks = {track("Hips", ClipChannel::Position, {key(0, {0, 1, 0}), key(1, {0, 1, 1})})};
    shortData.events = {event(0.999f, "endShort")};
    ClipData longData;
    longData.wrap = ClipWrapMode::Loop;
    longData.tracks = {track("Hips", ClipChannel::Position, {key(0, {0, 1, 0}), key(3, {0, 1, 3})})};
    longData.events = {event(2.999f, "endLong")};
    const std::string shortClip = clip("walkShort", shortData);
    const std::string longClip3 = clip("walkLong", longData);
    StateDef walk = state("Walk", "");
    walk.variations = {variation(shortClip), variation(longClip3)};
    walk.pickOn = VariationPickOn::EachLoop;
    AnimatorComponent& component = animator(controllerFile("eachloop", controller({}, {walk})));
    component.applyRootMotion = true;
    std::vector<std::string> fired;
    component.onEvent.add("variations", [&fired](const AnimationEvent& e){ fired.push_back(e.functionName); });
    step(0.0);
    ASSERT_TRUE(instance().bound);
    const int first = instance().currentState(0).variation;
    int completedShort = 0, completedLong = 0;
    int playing = first;
    for (int i = 0; i < 60 * 12; i++){
        step(kVariationsDt);
        const int now = instance().currentState(0).variation;
        if (now != playing){
            (playing == 0 ? completedShort : completedLong)++;
            playing = now;
        }
    }
    ASSERT_GE(completedShort + completedLong, 4) << "Avoid Repeat alternates the two clips";
    size_t shortEvents = 0, longEvents = 0;
    for (const std::string& name : fired){
        shortEvents += name == "endShort";
        longEvents += name == "endLong";
    }
    EXPECT_EQ(shortEvents, (size_t)completedShort) << "each short cycle's last event fires once, at its own end";
    EXPECT_EQ(longEvents, (size_t)completedLong) << "each long cycle's last event fires once, never at the pick";
    EXPECT_NEAR(position(root).z, 12.0f, 0.02f) << "12 s at 1 m/s: no root motion of a part that never played";
}

TEST_F(AnimatorVariations, ExitTimeUsesTheChosenClip){
    // the Motion lasts 1 s, the only playable variation 3 s: exit time 1 is at 3 s
    StateDef idle = state("Idle", a);
    idle.variations = {variation(longClip), variation(b, 0.0f)};
    TransitionDef t = transition("Next");
    t.hasExitTime = true;
    t.exitTime = 1.0f;
    idle.transitions.push_back(t);
    start(controller({}, {idle, state("Next", b)}));
    EXPECT_EQ(instance().currentState(0).variation, 0);
    EXPECT_NEAR(instance().currentState(0).length, 3.0f, 1e-4f);
    float time = 0.0f, switched = -1.0f;
    for (int i = 0; i < 60 * 5 && switched < 0.0f; i++){
        step(kVariationsDt);
        time += kVariationsDt;
        if (instance().currentState(0).name == "Next") switched = time;
    }
    EXPECT_NEAR(switched, 3.0f, kVariationsDt + 1e-4f);
    // the next state has its own clip's length from its first update
    step(kVariationsDt);
    EXPECT_NEAR(instance().currentState(0).length, 1.0f, 1e-4f);
}

TEST_F(AnimatorVariations, WritesTheParameterAndStateInfo){
    StateDef idle = state("Idle", "");
    idle.variations = {variation(a, 0.0f), variation(b), variation(c, 0.0f)};
    idle.variationParameter = "Pick";
    start(controller({parameter("Pick", AnimatorParameterType::Int, -5.0f)}, {idle, state("Other", a)}));
    const AnimatorInstance::StateInfo info = instance().currentState(0);
    EXPECT_EQ(info.variation, 1);
    EXPECT_EQ(info.variationCount, 3);
    EXPECT_EQ(info.variationClip, b);
    EXPECT_EQ(instance().getParameter("Pick"), 1.0f);
    step(kVariationsDt, 3);
    EXPECT_NEAR(position(hips).x, 10.0f, 1e-4f) << "the chosen clip plays";

    // crossFade enters too
    instance().crossFade("Other", 0.1f, true, 0, 0.0f);
    step(kVariationsDt, 20);
    instance().setFloat("Pick", -1.0f);
    instance().crossFade("Idle", 0.1f, true, 0, 0.0f);
    EXPECT_EQ(instance().nextState(0).variation, 1);
    EXPECT_EQ(instance().getParameter("Pick"), 1.0f);

    // all weights 0: no pick, the Motion plays
    StateDef none = state("Idle", a);
    none.variations = {variation(b, 0.0f)};
    start(controller({}, {none}));
    EXPECT_EQ(instance().currentState(0).variation, -1);
    EXPECT_EQ(instance().currentState(0).variationCount, 1);
}

TEST_F(AnimatorVariations, NoVariationsDrawNothing){
    StateDef idle = state("Idle", a);
    TransitionDef t = transition("Other");
    t.hasExitTime = true;
    t.exitTime = 1.0f;
    idle.transitions.push_back(t);
    StateDef other = state("Other", b);
    TransitionDef back = transition("Idle");
    back.hasExitTime = true;
    back.exitTime = 1.0f;
    other.transitions.push_back(back);
    start(controller({}, {idle, other}));
    EXPECT_TRUE(instance().lastVariations.empty());
    const uint64_t before = instance().randomState;
    step(kVariationsDt, 60 * 4);
    EXPECT_EQ(instance().randomState, before) << "no draw without variations";
    EXPECT_EQ(instance().currentState(0).variation, -1);
}

// Lua (R53): the state info's variation and variationClip, and setRandomSeed replaying the picks
TEST_F(AnimatorVariations, LuaReadsTheVariationAndSetsTheSeed){
    StateDef idle = state("Idle", "");
    idle.variations = {variation(a), variation(b), variation(c)};
    start(controller({}, {idle, state("Other", a)}));
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_TRUE(L != nullptr);
    luabridge::setGlobal(L, Animator(&scene, root), "varAnimator");
    ASSERT_EQ(luaL_dostring(L,
        "local a = varAnimator\n"
        "local function picks()\n"
        "  local out = {}\n"
        "  for i = 1, 12 do a:play('Other') a:play('Idle') out[#out + 1] = a:getCurrentState(0).variation end\n"
        "  return table.concat(out, ',')\n"
        "end\n"
        "a:setRandomSeed(99)\n"
        "local first = picks()\n"
        "a:setRandomSeed(99)\n"
        "local second = picks()\n"
        "local info = a:getCurrentState(0)\n"
        "varResult = tostring(first == second) .. '|' .. first .. '|' .. tostring(info.variationClip ~= '')"), LUA_OK)
        << lua_tostring(L, -1);
    lua_getglobal(L, "varResult");
    const std::string result = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    EXPECT_EQ(result.substr(0, 5), "true|") << result;
    EXPECT_EQ(result.substr(result.size() - 5), "|true") << result;
    EXPECT_EQ(result.find("-1"), std::string::npos) << result;
}

// R45 (review F11): two Animators of one prefab (the same names under one parent) get different
// default seeds, so a crowd does not pick in lockstep; the same scene gets the same seeds again
TEST_F(AnimatorVariations, SameNamedSiblingsGetTheirOwnSeed){
    StateDef idle = state("Idle", "");
    idle.variations = {variation(a), variation(b), variation(c)};
    const std::string path = controllerFile("crowd", controller({}, {idle}));
    const Entity crowd = node(NULL_ENTITY, "Crowd", Vector3(0, 0, 0));
    const Entity first = node(crowd, "Goblin", Vector3(0, 0, 0));
    const Entity second = node(crowd, "Goblin", Vector3(1, 0, 0));
    animator(path, first);
    animator(path, second);
    step(0.0);
    ASSERT_TRUE(instance(first).controller && instance(second).controller);
    EXPECT_NE(instance(first).randomSeed, instance(second).randomSeed);
    EXPECT_FALSE(instance(first).randomSeedSet) << "a default seed, not a script's";
}

TEST(AnimatorVariationsIO, KeysAreWrittenOnlyWhenSet){
    ControllerDef def = controller({parameter("Pick", AnimatorParameterType::Int)}, {state("Idle", "a.anim")});
    const std::string plain = writeController(def);
    for (const char* key : {"variations", "avoid_repeat", "pick_on", "variation_parameter"}) EXPECT_EQ(plain.find(key), std::string::npos) << key;
    ControllerParseResult plainParsed = parseController(plain);
    ASSERT_TRUE(plainParsed.ok);
    EXPECT_EQ(writeController(plainParsed.data), plain) << "an old controller re-saves byte for byte";

    StateDef& idle = def.layers[0].machine.states[0];
    idle.variations = {variation("b.anim"), variation("c.anim", 2.5f)};
    idle.avoidRepeat = false;
    idle.pickOn = VariationPickOn::EachLoop;
    idle.variationParameter = "Pick";
    const std::string text = writeController(def);
    EXPECT_NE(text.find("\"variations\": ["), std::string::npos) << text;
    EXPECT_NE(text.find("{\"path\": \"b.anim\"}"), std::string::npos) << text;
    const size_t weight = text.find("\"weight\": 2.5");
    ASSERT_NE(weight, std::string::npos) << text;
    EXPECT_EQ(text.find("\"weight\"", weight + 2), std::string::npos) << "a weight of 1 is not written";
    EXPECT_NE(text.find("\"avoid_repeat\": false"), std::string::npos);
    EXPECT_NE(text.find("\"pick_on\": \"each_loop\""), std::string::npos);
    EXPECT_NE(text.find("\"variation_parameter\": \"Pick\""), std::string::npos);
    EXPECT_NE(text.find("\"version\": 2"), std::string::npos) << "no version bump";
    ControllerParseResult parsed = parseController(text);
    ASSERT_TRUE(parsed.ok) << parsed.error.toString();
    const StateDef& read = parsed.data.layers[0].machine.states[0];
    ASSERT_EQ(read.variations.size(), 2u);
    EXPECT_EQ(read.variations[1].clip.path, "c.anim");
    EXPECT_EQ(read.variations[1].weight, 2.5f);
    EXPECT_FALSE(read.avoidRepeat);
    EXPECT_EQ(read.pickOn, VariationPickOn::EachLoop);
    EXPECT_EQ(read.variationParameter, "Pick");
    EXPECT_TRUE(read.unknownKeys.empty());
    EXPECT_EQ(writeController(parsed.data), text);

    // a clip move rewrites a variation's reference too
    visitControllerRefs(parsed.data, [](AnimatorAssetRef& ref, const std::string&){
        if (ref.path == "c.anim") ref.path = "moved/c.anim";
    });
    EXPECT_EQ(parsed.data.layers[0].machine.states[0].variations[1].clip.path, "moved/c.anim");

    // removing the parameter clears it
    removeParameterReferences(parsed.data, "Pick");
    EXPECT_TRUE(parsed.data.layers[0].machine.states[0].variationParameter.empty());

    // a weight out of range is clamped with a warning
    std::string wild = text;
    wild.replace(wild.find("2.5"), 3, "500");
    ControllerParseResult clamped = parseController(wild);
    ASSERT_TRUE(clamped.ok);
    EXPECT_EQ(clamped.data.layers[0].machine.states[0].variations[1].weight, VARIATION_WEIGHT_MAX);
    EXPECT_FALSE(clamped.warnings.empty());
}

TEST(AnimatorVariationsIO, ValidatorFindings){
    ControllerDef def = controller({parameter("Pick", AnimatorParameterType::Float)}, {state("Idle", ""), state("Tree", ""), state("Ok", "")});
    StateMachineDef& machine = def.layers[0].machine;
    machine.states[0].variations = {variation("a.anim", 0.0f), variation("", 1.0f), variation("missing.anim", 0.0f)};
    machine.states[0].variationParameter = "Pick";
    machine.states[1].motion.tree.emplace_back();
    machine.states[1].motion.tree.front().children.emplace_back();
    machine.states[1].motion.tree.front().children.back().motion.clip.path = "a.anim";
    machine.states[1].variations = {variation("a.anim")};
    machine.states[2].variations = {variation("a.anim"), variation("missing.anim")};
    for (StateDef& s : machine.states){
        TransitionDef out = transition("Ok");
        out.hasExitTime = true;
        s.transitions.push_back(out);
    }
    const std::vector<ClipWarning> warnings = validateController(def, [](const std::string& clip){
        ControllerClipInfo info;
        info.loads = clip != "missing.anim";
        info.loops = true;
        return info;
    });
    auto has = [&](const std::string& path, const std::string& text){
        for (const ClipWarning& w : warnings) if (w.path == path && w.message.find(text) != std::string::npos) return true;
        return false;
    };
    const std::string at = "layers[0].state_machine.states";
    EXPECT_TRUE(has(at + "[0].variations", "add up to 0"));
    EXPECT_TRUE(has(at + "[0].variations[1].clip", "without a path plays nothing")) << "the Motion clip's message";
    EXPECT_TRUE(has(at + "[0].variation_parameter", "not an Int"));
    EXPECT_TRUE(has(at + "[1].variations", "Blend Tree"));
    EXPECT_TRUE(has(at + "[2].variations[1].clip", "does not load"));
    EXPECT_FALSE(has(at + "[2].variations", "add up to 0"));
}

} // namespace AnimatorVariationsTest_cpp
