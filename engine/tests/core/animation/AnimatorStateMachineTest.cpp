// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Animator's state machine (docs/specs/S21-animation.md AC3, R4, R5, D5): exit time every
// loop below 1 and once from 1, Any State first, triggers consumed once and kept until used,
// interruption sources and ordered interruption, sub-state machine entry and exit, no transition
// to self unless allowed, and an interrupted crossfade that blends on without a jump.

#include <gtest/gtest.h>

#include "AnimatorTestUtil.h"

#include "script/LuaBinding.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <cmath>

namespace AnimatorStateMachineTest_cpp {

using namespace jasperengine;
using namespace jasperengine::anim;
using namespace animatortest;

namespace {

    constexpr float kAnimatorStateMachineDt = 1.0f / 60.0f;

    class AnimatorStateMachine : public ::testing::Test, public AnimatorFixture {
    protected:
        std::string a, b, c, d;

        void SetUp() override{
            a = clip("a", hold("Hips", Vector3(0, 0, 0)));
            b = clip("b", hold("Hips", Vector3(10, 0, 0)));
            c = clip("c", hold("Hips", Vector3(-10, 0, 0)));
            d = clip("d", hold("Hips", Vector3(0, 0, 10)));
        }

        int files = 0;

        // a file of its own each time (the asset pool keeps a path's first load)
        void start(const ControllerDef& def){
            animator(controllerFile("controller" + std::to_string(files++), def));
            step(0.0);
            ASSERT_TRUE(instance().bound);
        }

        std::string current(){ return instance().currentState(0).name; }
        std::string next(){ return instance().nextState(0).name; }
        Animator object(){ return Animator(&scene, root); }
    };

}

TEST_F(AnimatorStateMachine, ExitTimeEachLoop){
    StateDef sa = state("A", a);
    TransitionDef t = transition("B", {condition("Go", AnimatorConditionMode::If)});
    t.hasExitTime = true;
    t.exitTime = 0.75f;
    sa.transitions.push_back(t);
    start(controller({parameter("Go", AnimatorParameterType::Bool)}, {sa, state("B", b)}));
    // the condition turns true after the first loop's 0.75: the transition waits for 1.75
    float time = 0.0f;
    while (time < 1.0f){
        step(kAnimatorStateMachineDt);
        time += kAnimatorStateMachineDt;
        ASSERT_EQ(current(), "A") << time;
    }
    object().setBool("Go", true);
    float switched = -1.0f;
    for (int i = 0; i < 120 && switched < 0.0f; i++){
        step(kAnimatorStateMachineDt);
        time += kAnimatorStateMachineDt;
        if (current() == "B") switched = time;
    }
    EXPECT_NEAR(switched, 1.75f, kAnimatorStateMachineDt + 1e-4f);
}

TEST_F(AnimatorStateMachine, ExitTimeOnce){
    StateDef sa = state("A", a);
    TransitionDef t = transition("B");
    t.hasExitTime = true;
    t.exitTime = 1.5f;
    sa.transitions.push_back(t);
    start(controller({}, {sa, state("B", b)}));
    float time = 0.0f, switched = -1.0f;
    for (int i = 0; i < 200 && switched < 0.0f; i++){
        step(kAnimatorStateMachineDt);
        time += kAnimatorStateMachineDt;
        if (current() == "B") switched = time;
    }
    EXPECT_NEAR(switched, 1.5f, kAnimatorStateMachineDt + 1e-4f) << "an exit-time-only transition fires on exit time alone";

    // a condition that is false at 1.5 is not tried again later
    StateDef sa2 = state("A", a);
    TransitionDef late = transition("B", {condition("Go", AnimatorConditionMode::If)});
    late.hasExitTime = true;
    late.exitTime = 1.5f;
    sa2.transitions.push_back(late);
    start(controller({parameter("Go", AnimatorParameterType::Bool)}, {sa2, state("B", b)}));
    object().play("A", 0, 0.0f);
    step(kAnimatorStateMachineDt, 100);
    object().setBool("Go", true);
    step(kAnimatorStateMachineDt, 120);
    EXPECT_EQ(current(), "A");
}

TEST_F(AnimatorStateMachine, AnyStateFirst){
    StateDef sa = state("A", a);
    sa.transitions.push_back(transition("B", {condition("Go", AnimatorConditionMode::If)}));
    ControllerDef def = controller({parameter("Go", AnimatorParameterType::Bool)}, {sa, state("B", b), state("C", c)});
    def.layers[0].machine.anyState.push_back(transition("C", {condition("Go", AnimatorConditionMode::If)}));
    start(def);
    object().setBool("Go", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "C");
}

TEST_F(AnimatorStateMachine, TriggerConsumedOnce){
    StateDef sa = state("A", a);
    sa.transitions.push_back(transition("B", {condition("T", AnimatorConditionMode::If)}));
    sa.transitions.push_back(transition("C", {condition("T", AnimatorConditionMode::If)}));
    StateDef sb = state("B", b);
    sb.transitions.push_back(transition("C", {condition("T", AnimatorConditionMode::If)}));
    start(controller({parameter("T", AnimatorParameterType::Trigger)}, {sa, sb, state("C", c)}));
    object().setTrigger("T");
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "B") << "the first eligible transition takes it";
    EXPECT_EQ(object().getBool("T"), false) << "consumed";
    step(kAnimatorStateMachineDt, 10);
    EXPECT_EQ(current(), "B") << "the trigger was used once";
}

TEST_F(AnimatorStateMachine, TriggerPersistsUntilUsed){
    StateDef sa = state("A", a);
    sa.transitions.push_back(transition("B", {condition("T", AnimatorConditionMode::If), condition("Ready", AnimatorConditionMode::If)}));
    start(controller({parameter("T", AnimatorParameterType::Trigger), parameter("Ready", AnimatorParameterType::Bool)}, {sa, state("B", b)}));
    object().setTrigger("T");
    step(kAnimatorStateMachineDt, 30);
    EXPECT_EQ(current(), "A");
    EXPECT_TRUE(object().getBool("T")) << "kept until a transition uses it";
    object().setBool("Ready", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "B");
    EXPECT_FALSE(object().getBool("T"));
    // resetTrigger clears one that waits
    object().play("A");
    object().setBool("Ready", false);
    object().setTrigger("T");
    object().resetTrigger("T");
    object().setBool("Ready", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "A");
}

// #556: a trigger set with a max age that no transition takes in time is reset then (the latch
// stays the default); a script asks whether the controller has a state. Owner decision 2026-12-08
// (#556): an age of 0 changed meaning, from no limit to the next update only (a negative age is no
// limit now)
TEST_F(AnimatorStateMachine, TriggerWithAMaxAgeExpiresUntakenAndZeroIsTheNextUpdateOnly){
    StateDef sa = state("A", a);
    sa.transitions.push_back(transition("B", {condition("T", AnimatorConditionMode::If), condition("Ready", AnimatorConditionMode::If)}));
    start(controller({parameter("T", AnimatorParameterType::Trigger), parameter("Ready", AnimatorParameterType::Bool)}, {sa, state("B", b)}));
    object().setTrigger("T", 0.25f);
    step(kAnimatorStateMachineDt, 12);
    EXPECT_TRUE(object().getBool("T")) << "set 0.2 s ago: still waiting";
    step(kAnimatorStateMachineDt, 6);
    EXPECT_FALSE(object().getBool("T")) << "0.3 s untaken: reset";
    object().setBool("Ready", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "A") << "an expired trigger fires nothing later";
    // taken within its age: consumed as any trigger
    object().setTrigger("T", 0.25f);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "B");
    EXPECT_FALSE(object().getBool("T"));
    // a plain setTrigger after one with an age latches again; a negative age is no age
    object().play("A");
    object().setBool("Ready", false);
    object().setTrigger("T", 0.1f);
    object().setTrigger("T");
    step(kAnimatorStateMachineDt, 30);
    EXPECT_TRUE(object().getBool("T"));
    object().resetTrigger("T");
    object().setTrigger("T", -1.0f);
    step(kAnimatorStateMachineDt, 30);
    EXPECT_TRUE(object().getBool("T"));
    // an age of 0: no transition can take it in the next update, so it is gone after it and fires
    // nothing later
    object().resetTrigger("T");
    object().setTrigger("T", 0.0f);
    EXPECT_TRUE(object().getBool("T")) << "set until the next update";
    step(kAnimatorStateMachineDt);
    EXPECT_FALSE(object().getBool("T")) << "dropped by the update that could not take it";
    object().setBool("Ready", true);
    step(kAnimatorStateMachineDt, 3);
    EXPECT_EQ(current(), "A") << "a dropped one-update trigger fires nothing later";
    // a transition can take it in the next update: it fires, once
    object().setTrigger("T", 0.0f);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "B");
    EXPECT_FALSE(object().getBool("T")) << "consumed";
    object().play("A");
    step(kAnimatorStateMachineDt, 3);
    EXPECT_EQ(current(), "A") << "consumed once: it does not fire again";
    object().setBool("Ready", false);

    EXPECT_TRUE(object().hasState("B"));
    EXPECT_TRUE(object().hasState("Base Layer.B"));
    EXPECT_TRUE(object().hasState("B", 0));
    EXPECT_FALSE(object().hasState("B", 1));
    EXPECT_FALSE(object().hasState("Nope"));

    // from Lua
    object().resetTrigger("T");
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_TRUE(L != nullptr);
    luabridge::setGlobal(L, object(), "smAnimator");
    ASSERT_EQ(luaL_dostring(L,
        "smAnimator:setTrigger('T', 0.05)\n"
        "smResult = tostring(smAnimator:hasState('A')) .. '|' .. tostring(smAnimator:hasState('A', 0)) .. '|' ..\n"
        "  tostring(smAnimator:hasState('Nope')) .. '|' .. tostring(smAnimator:getBool('T'))"), LUA_OK) << lua_tostring(L, -1);
    step(kAnimatorStateMachineDt, 6);
    ASSERT_EQ(luaL_dostring(L, "smResult = smResult .. '|' .. tostring(smAnimator:getBool('T'))"), LUA_OK) << lua_tostring(L, -1);
    lua_getglobal(L, "smResult");
    const std::string result = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    EXPECT_EQ(result, "true|true|false|true|false");
    luabridge::setGlobal(L, luabridge::LuaRef(L), "smAnimator");
}

TEST_F(AnimatorStateMachine, InterruptionNextThenCurrent){
    StateDef sa = state("A", a);
    TransitionDef toB = transition("B", {condition("GoB", AnimatorConditionMode::If)}, 0.5f);
    toB.interruptionSource = TransitionInterruptionSource::NextThenCurrent;
    sa.transitions.push_back(toB);
    sa.transitions.push_back(transition("C", {condition("GoC", AnimatorConditionMode::If)}, 0.5f));
    StateDef sb = state("B", b);
    sb.transitions.push_back(transition("D", {condition("GoD", AnimatorConditionMode::If)}, 0.5f));
    start(controller({parameter("GoB", AnimatorParameterType::Bool), parameter("GoC", AnimatorParameterType::Bool),
                      parameter("GoD", AnimatorParameterType::Bool)}, {sa, sb, state("C", c), state("D", d)}));
    object().setBool("GoB", true);
    step(kAnimatorStateMachineDt);
    ASSERT_TRUE(instance().isInTransition(0));
    EXPECT_EQ(next(), "B");
    object().setBool("GoB", false);
    object().setBool("GoC", true);
    object().setBool("GoD", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(next(), "D") << "the next state's transitions first";
    // None: nothing interrupts
    StateDef sa2 = state("A", a);
    sa2.transitions.push_back(transition("B", {condition("GoB", AnimatorConditionMode::If)}, 0.5f));
    sa2.transitions.push_back(transition("C", {condition("GoC", AnimatorConditionMode::If)}, 0.5f));
    start(controller({parameter("GoB", AnimatorParameterType::Bool), parameter("GoC", AnimatorParameterType::Bool)},
                     {sa2, state("B", b), state("C", c)}));
    object().play("A");
    object().setBool("GoB", true);
    object().setBool("GoC", false);
    step(kAnimatorStateMachineDt);
    object().setBool("GoC", true);
    step(kAnimatorStateMachineDt, 5);
    EXPECT_EQ(next(), "B");
}

TEST_F(AnimatorStateMachine, OrderedInterruption){
    StateDef sa = state("A", a);
    sa.transitions.push_back(transition("C", {condition("GoC", AnimatorConditionMode::If)}, 0.5f));
    TransitionDef toB = transition("B", {condition("GoB", AnimatorConditionMode::If)}, 0.5f);
    toB.interruptionSource = TransitionInterruptionSource::Current;
    toB.orderedInterruption = true;
    sa.transitions.push_back(toB);
    sa.transitions.push_back(transition("D", {condition("GoD", AnimatorConditionMode::If)}, 0.5f));
    start(controller({parameter("GoB", AnimatorParameterType::Bool), parameter("GoC", AnimatorParameterType::Bool),
                      parameter("GoD", AnimatorParameterType::Bool)}, {sa, state("B", b), state("C", c), state("D", d)}));
    object().setBool("GoB", true);
    step(kAnimatorStateMachineDt);
    ASSERT_EQ(next(), "B");
    object().setBool("GoD", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(next(), "B") << "a later transition does not interrupt an ordered one";
    object().setBool("GoC", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(next(), "C") << "an earlier one does";
}

TEST_F(AnimatorStateMachine, SubStateEntryExit){
    ControllerDef def;
    def.parameters = {parameter("GoSub", AnimatorParameterType::Bool), parameter("Flag", AnimatorParameterType::Bool),
                      parameter("GoExit", AnimatorParameterType::Bool), parameter("Flag2", AnimatorParameterType::Bool)};
    LayerDef layer;
    layer.name = "Base Layer";
    StateDef idle = state("Idle", a);
    idle.transitions.push_back(transition("Sub", {condition("GoSub", AnimatorConditionMode::If)}));
    StateMachineDef sub;
    sub.name = "Sub";
    sub.defaultState = "S1";
    sub.entry.push_back(transition("S2", {condition("Flag", AnimatorConditionMode::If)}));
    StateDef s1 = state("S1", b);
    s1.transitions.push_back(transition("Exit", {condition("GoExit", AnimatorConditionMode::If)}));
    sub.states = {s1, state("S2", c)};
    sub.exitTransitions.push_back(transition("Idle2", {condition("Flag2", AnimatorConditionMode::If)}));
    layer.machine.states = {idle, state("Idle2", d)};
    layer.machine.subMachines.push_back(sub);
    def.layers.push_back(layer);
    start(def);
    EXPECT_EQ(current(), "Idle");
    object().setBool("Flag", true);
    object().setBool("GoSub", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(instance().currentState(0).fullPath, "Base Layer.Sub.S2") << "the entry transition";

    start(def);
    object().play("Idle");
    object().setBool("Flag", false);
    object().setBool("GoSub", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "S1") << "the default state";
    object().setBool("GoSub", false);
    object().setBool("Flag2", true);
    object().setBool("GoExit", true);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "Idle2") << "Exit takes the parent's transitions out of the sub-machine";

    object().play("Base Layer.Sub.S1");
    object().setBool("Flag2", false);
    step(kAnimatorStateMachineDt);
    EXPECT_EQ(current(), "Idle") << "without one: the parent's entry (its default)";
}

TEST_F(AnimatorStateMachine, NoTransitionToSelfUnlessAllowed){
    ControllerDef def = controller({parameter("Hold", AnimatorParameterType::Bool)}, {state("A", a)});
    TransitionDef any = transition("A", {condition("Hold", AnimatorConditionMode::If)});
    def.layers[0].machine.anyState.push_back(any);
    start(def);
    object().setBool("Hold", true);
    step(kAnimatorStateMachineDt, 30);
    EXPECT_GT(instance().currentState(0).normalizedTime, 0.4f) << "A keeps playing";

    def.layers[0].machine.anyState[0].canTransitionToSelf = true;
    start(def);
    object().setBool("Hold", true);
    step(kAnimatorStateMachineDt, 30);
    EXPECT_LT(instance().currentState(0).normalizedTime, 2.0f * kAnimatorStateMachineDt) << "restarted every update";
}

TEST_F(AnimatorStateMachine, InterruptedBlendIsContinuous){
    StateDef sa = state("A", a);
    sa.transitions.push_back(transition("B", {condition("GoB", AnimatorConditionMode::If)}, 1.0f));
    ControllerDef def = controller({parameter("GoB", AnimatorParameterType::Bool), parameter("Hit", AnimatorParameterType::Trigger)},
                                   {sa, state("B", b), state("C", c)});
    TransitionDef hit = transition("C", {condition("Hit", AnimatorConditionMode::If)}, 1.0f);
    def.layers[0].machine.anyState.push_back(hit);
    start(def);
    object().setBool("GoB", true);
    float previous = position(hips).x;
    float maxStep = 0.0f;
    for (int i = 0; i < 30; i++){
        step(kAnimatorStateMachineDt);
        maxStep = std::max(maxStep, std::fabs(position(hips).x - previous));
        previous = position(hips).x;
    }
    object().setTrigger("Hit");
    float interruptStep = 0.0f;
    for (int i = 0; i < 90; i++){
        step(kAnimatorStateMachineDt);
        interruptStep = std::max(interruptStep, std::fabs(position(hips).x - previous));
        previous = position(hips).x;
    }
    EXPECT_TRUE(instance().currentState(0).name == "C");
    EXPECT_LE(interruptStep, maxStep * 1.5f + 1e-4f) << "the snapshot blends on from where the pose was";
    EXPECT_NEAR(position(hips).x, -10.0f, 1e-4f);
}

TEST_F(AnimatorStateMachine, CrossFadeAndPlayFromScripts){
    start(controller({}, {state("A", a), state("B", b)}));
    Animator animator = object();
    animator.crossFadeInFixedTime("B", 0.5f);
    step(0.25);
    EXPECT_TRUE(animator.isInTransition(0));
    EXPECT_NEAR(position(hips).x, 5.0f, 1e-3f);
    step(0.3);
    EXPECT_EQ(current(), "B");
    animator.play("A", 0, 0.5f);
    step(0.0);
    EXPECT_EQ(current(), "A");
    EXPECT_NEAR(instance().currentState(0).normalizedTime, 0.5f, 1e-6f);
    // an unknown state warns once and does nothing
    animtest::takeWarnings();
    animator.play("Nope");
    animator.play("Nope");
    size_t warnings = 0;
    for (const std::string& w : animtest::takeWarnings()) warnings += w.find("unknown state \"Nope\"") != std::string::npos;
    EXPECT_EQ(warnings, 1u);
}

}  // namespace AnimatorStateMachineTest_cpp
