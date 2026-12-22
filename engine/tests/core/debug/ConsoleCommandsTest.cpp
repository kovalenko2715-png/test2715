// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The console's command registry (docs/specs/dev-console-for-agents.md, AC1-AC11): typed
// arguments and the messages that name the fix, untyped words, aliases, the result's lines, log and
// value, shadowed built-ins, help, completion, the cheat flag, the gate, nesting, and no storage
// until the first use. Console variables (docs/specs/console-variables-and-remote-console.md,
// AC1-AC6): read, set, clamp, find, differences, reset, toggle, callbacks, cheat reversion. Nothing
// here needs the HTML UI module.

#include "debug/ConsoleCommands.h"
#include "debug/DebugOverlay.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "component/Transform.h"
#include "util/FunctionSubscribe.h"
#include "../ecs/EcsTestUtil.h"

#include "AllocationCounter.h"
#include "LogCapture.h"

#include <gtest/gtest.h>

#include <string>
#include <thread>
#include <vector>

namespace ConsoleCommandsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::console;
using jasperengine::test::LogCapture;

namespace {

    class ConsoleCommands : public ::testing::Test {
    protected:
        void SetUp() override{
            console::reset();
            console::setCommandsEnabled(true);
        }
        void TearDown() override{
            Engine::setScene(nullptr);
            Events::onCheatUsed.remove("console-test");
            console::reset();
        }
    };

    ArgSpec consoleArg(const char* name, ArgType type, bool optional = false){
        ArgSpec spec;
        spec.name = name;
        spec.type = type;
        spec.optional = optional;
        return spec;
    }

    // a typed command that keeps its last call's arguments
    struct Recorder {
        std::vector<ArgValue> args;
        std::vector<std::string> words;
        int runs = 0;
    };

    bool addRecorded(const std::string& name, std::vector<ArgSpec> args, Recorder& recorder, bool cheat = false,
                     std::vector<std::string> aliases = {}, std::string* error = nullptr){
        CommandSpec spec;
        spec.name = name;
        spec.args = std::move(args);
        spec.cheat = cheat;
        spec.aliases = std::move(aliases);
        spec.run = [&recorder](Call& call){
            recorder.args = call.args();
            recorder.words = call.words();
            recorder.runs++;
        };
        return console::add(std::move(spec), error);
    }

    void addGive(Recorder& recorder){
        ArgSpec item = consoleArg("item", ArgType::Enum);
        item.choices = {"gold", "gem", "key"};
        ArgSpec count = consoleArg("count", ArgType::Int, true);
        count.defaultValue = "1";
        count.min = 1;
        count.max = 999;
        CommandSpec spec;
        spec.name = "give";
        spec.description = "adds an item";
        spec.aliases = {"g"};
        spec.cheat = true;
        spec.args = {item, count};
        spec.run = [&recorder](Call& call){
            recorder.args = call.args();
            recorder.runs++;
        };
        ASSERT_TRUE(console::add(std::move(spec)));
    }

    std::string usageError(const Result& result){
        return result.error + " Usage: " + result.usage;
    }

}

// AC1: every type, ranges, hex, enum prefixes, vector3, #id and path GameObjects, rest, escaped quotes
TEST_F(ConsoleCommands, TypedArgumentsParseOrNameTheFix){
    Scene scene;
    const Entity hero = test::makeTransformEntity(scene);
    scene.setEntityName(hero, "Hero");
    const Entity parent = test::makeTransformEntity(scene);
    scene.setEntityName(parent, "Parent");
    const Entity child = test::makeTransformEntity(scene, parent);
    scene.setEntityName(child, "Child");
    Engine::setScene(&scene);

    Recorder give;
    addGive(give);
    Result r = console::execute("give gold 10");
    ASSERT_TRUE(r.ok()) << r.error;
    EXPECT_EQ(r.command, "give");
    EXPECT_EQ(give.args[0].text, "gold");
    EXPECT_EQ(give.args[1].i, 10);
    r = console::execute("G GOL");
    ASSERT_TRUE(r.ok()) << r.error << " (alias, case, a unique prefix)";
    EXPECT_EQ(r.command, "give");
    EXPECT_EQ(give.args[0].text, "gold");
    EXPECT_EQ(give.args[1].i, 1) << "the default";
    EXPECT_TRUE(give.args[1].given);
    EXPECT_TRUE(console::execute("give key 0x10").ok());
    EXPECT_EQ(give.args[1].i, 16);

    LogCapture log;
    r = console::execute("give gold lots");
    EXPECT_EQ(r.status, Status::Usage);
    EXPECT_EQ(usageError(r), "give: count must be a whole number from 1 to 999 (got \"lots\"). Usage: give <item> [count=1]");
    EXPECT_EQ(log.count(D_LOG_WARN, usageError(r)), 1u) << "the overlay shows it in the warning colour";
    EXPECT_EQ(console::execute("give gold 1000").error, "give: count must be a whole number from 1 to 999 (got \"1000\").");
    EXPECT_EQ(console::execute("give ruby").error, "give: item must be one of gold, gem, key (got \"ruby\").");
    EXPECT_EQ(console::execute("give g").error, "give: item must be one of gold, gem, key (got \"g\").") << "gold or gem";
    EXPECT_EQ(console::execute("give").error, "give: item is missing.");
    EXPECT_EQ(console::execute("give gold 1 2").error, "give: takes at most 2 words (got 3).");
    EXPECT_EQ(give.runs, 3) << "no usage error runs the command";

    Recorder num;
    ASSERT_TRUE(addRecorded("num", {consoleArg("n", ArgType::Int)}, num));
    EXPECT_TRUE(console::execute("num -5").ok());
    EXPECT_EQ(num.args[0].i, -5);
    EXPECT_TRUE(console::execute("num 9223372036854775807").ok());
    EXPECT_EQ(num.args[0].i, INT64_MAX);
    EXPECT_EQ(console::execute("num 9223372036854775808").error, "num: n must be a whole number (got \"9223372036854775808\").");
    EXPECT_EQ(console::execute("num 1.5").status, Status::Usage);

    Recorder flt;
    ArgSpec x = consoleArg("x", ArgType::Float);
    x.min = 0;
    x.max = 100;
    ASSERT_TRUE(addRecorded("flt", {x}, flt));
    EXPECT_TRUE(console::execute("flt 0.5").ok());
    EXPECT_DOUBLE_EQ(flt.args[0].f, 0.5);
    EXPECT_EQ(console::execute("flt inf").error, "flt: x must be a number from 0 to 100 (got \"inf\").");
    EXPECT_EQ(console::execute("flt 101").status, Status::Usage);

    Recorder flag;
    ASSERT_TRUE(addRecorded("flag", {consoleArg("on", ArgType::Bool)}, flag));
    EXPECT_TRUE(console::execute("flag YES").ok());
    EXPECT_TRUE(flag.args[0].b);
    EXPECT_TRUE(console::execute("flag 0").ok());
    EXPECT_FALSE(flag.args[0].b);
    EXPECT_EQ(console::execute("flag maybe").error, "flag: on must be true or false (on/off, yes/no, 1/0) (got \"maybe\").");

    Recorder pos;
    ASSERT_TRUE(addRecorded("pos", {consoleArg("p", ArgType::Vector3)}, pos));
    EXPECT_TRUE(console::execute("pos 1,2.5,-3").ok());
    EXPECT_EQ(pos.args[0].v, Vector3(1.0f, 2.5f, -3.0f));
    EXPECT_EQ(console::execute("pos 1,2").error, "pos: p must be x,y,z (three numbers, as 1,0,-2.5) (got \"1,2\").");

    Recorder tp;
    ASSERT_TRUE(addRecorded("tp", {consoleArg("target", ArgType::GameObject)}, tp));
    EXPECT_TRUE(console::execute("tp Hero").ok());
    EXPECT_EQ(tp.args[0].entity, hero);
    EXPECT_EQ(tp.args[0].scene, &scene);
    EXPECT_TRUE(console::execute("tp #" + std::to_string(child)).ok());
    EXPECT_EQ(tp.args[0].entity, child);
    EXPECT_TRUE(console::execute("tp Parent/Child").ok());
    EXPECT_EQ(tp.args[0].entity, child);
    EXPECT_TRUE(console::execute("tp /Parent/Child").ok());
    EXPECT_EQ(console::execute("tp /Child").status, Status::Usage) << "not a root";
    r = console::execute("tp Hero2");
    EXPECT_EQ(usageError(r), "tp: no GameObject \"Hero2\" (did you mean \"Hero\"?). Usage: tp <target>");
    EXPECT_EQ(console::execute("tp #999999").error, "tp: no GameObject #999999 in the running scenes.");
    scene.setEntityActive(hero, false);
    EXPECT_EQ(console::execute("tp Hero").status, Status::Usage) << "active GameObjects only";

    Recorder say;
    ASSERT_TRUE(addRecorded("say", {consoleArg("who", ArgType::String), consoleArg("text", ArgType::Rest)}, say));
    EXPECT_TRUE(console::execute("say bob \"hello \\\"there\\\"\"  again  ").ok());
    EXPECT_EQ(say.args[0].text, "bob");
    EXPECT_EQ(say.args[1].text, "\"hello \\\"there\\\"\"  again") << "the rest of the line verbatim";
    EXPECT_TRUE(console::execute("say \"a \\\"b\\\" \\\\ c\" x").ok());
    EXPECT_EQ(say.args[0].text, "a \"b\" \\ c") << "escaped quotes and backslashes inside quotes";
    EXPECT_EQ(console::execute("say bob").error, "say: text is missing.");
    EXPECT_EQ(console::execute("say bob x").command, "say");
}

// AC2: an untyped command gets its words as they were; minArgs/maxArgs give usage results
TEST_F(ConsoleCommands, UntypedCountsAndLegacyWords){
    std::vector<std::string> got;
    ASSERT_TRUE(DebugOverlay::addCommand("god", "god mode", [&got](const std::vector<std::string>& words){ got = words; }));
    EXPECT_TRUE(DebugOverlay::executeCommand("god 1 two").ok());
    EXPECT_EQ(got, (std::vector<std::string>{"1", "two"}));
    DebugOverlay::executeCommand("god \"a b\" 'c d'");
    EXPECT_EQ(got, (std::vector<std::string>{"a b", "c d"}));
    EXPECT_FALSE(DebugOverlay::addCommand("Bad Name", "", [](const std::vector<std::string>&){}));

    CommandSpec pair;
    pair.name = "pair";
    pair.minArgs = 1;
    pair.maxArgs = 2;
    pair.run = [](Call&){};
    ASSERT_TRUE(console::add(pair));
    Result r = console::execute("pair");
    EXPECT_EQ(r.status, Status::Usage);
    EXPECT_EQ(usageError(r), "pair: takes at least 1 word (got 0). Usage: pair");
    EXPECT_EQ(console::execute("pair a b c").error, "pair: takes at most 2 words (got 3).");
    EXPECT_TRUE(console::execute("pair a b").ok());
}

// AC3: a colliding alias registers nothing and names the holder; replacing replaces the aliases
TEST_F(ConsoleCommands, AliasesRegisterAllOrNothing){
    Recorder grab, give;
    ASSERT_TRUE(addRecorded("grab", {}, grab, false, {"g", "gr"}));
    std::string error;
    EXPECT_FALSE(addRecorded("give", {}, give, false, {"gv", "g"}, &error));
    EXPECT_EQ(error, "alias 'g' is taken by 'grab'");
    EXPECT_EQ(console::find("give"), nullptr) << "nothing of it registered";
    EXPECT_EQ(console::find("gv"), nullptr);
    EXPECT_FALSE(addRecorded("g", {}, give, false, {}, &error));
    EXPECT_EQ(error, "'g' is taken by 'grab' (an alias)");
    EXPECT_FALSE(addRecorded("give", {}, give, false, {"grab"}, &error));
    EXPECT_EQ(error, "alias 'grab' is taken by 'grab'");
    EXPECT_FALSE(addRecorded("give", {}, give, false, {"clear"}, &error)) << "a built-in's name";

    ASSERT_TRUE(addRecorded("grab", {}, grab, false, {"take"}));
    EXPECT_EQ(console::find("g"), nullptr) << "the replaced command's aliases went with it";
    ASSERT_NE(console::find("take"), nullptr);
    EXPECT_EQ(console::find("take")->name, "grab");
    EXPECT_TRUE(addRecorded("give", {}, give, false, {"g"})) << "free again";
    EXPECT_EQ(console::execute("g").command, "give");
}

// AC4: print, an Info line, a warning and an error during the call; the echo is not a line
TEST_F(ConsoleCommands, ResultCarriesLinesLogAndValue){
    CommandSpec spec;
    spec.name = "rep";
    spec.run = [](Call& call){
        Log::print("captured");
        call.print("printed");
        Log::warn("careful");
        Log::error("broken");
        call.setValue(nlohmann::json{{"n", 3}});
    };
    ASSERT_TRUE(console::add(spec));
    LogCapture log;
    const Result r = console::execute("rep");
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.lines, (std::vector<std::string>{"printed", "captured"})) << "print first, then the captured lines";
    ASSERT_EQ(r.log.size(), 2u);
    EXPECT_EQ(r.log[0].level, LogLevel::Warn);
    EXPECT_EQ(r.log[0].message, "careful");
    EXPECT_EQ(r.log[1].level, LogLevel::Error);
    EXPECT_EQ(r.log[1].message, "broken");
    EXPECT_EQ(r.value, (nlohmann::json{{"n", 3}}));
    EXPECT_TRUE(log.contains("> rep")) << "the echo is logged";
    EXPECT_TRUE(log.contains("[rep] printed")) << "a printed line is logged with its prefix";

    // a failure: its message, logged as an error
    CommandSpec failing;
    failing.name = "nope2";
    failing.run = [](Call& call){ call.fail("not enough gold"); };
    ASSERT_TRUE(console::add(failing));
    const Result failed = console::execute("nope2");
    EXPECT_EQ(failed.status, Status::Failed);
    EXPECT_EQ(failed.error, "not enough gold");
    EXPECT_EQ(log.count(D_LOG_ERROR, "nope2: not enough gold"), 1u);

    // the empty line and an unknown name
    EXPECT_EQ(console::execute("   ").status, Status::Unknown);
    const Result unknown = console::execute("rpe");
    EXPECT_EQ(unknown.status, Status::Unknown);
    EXPECT_EQ(unknown.error, "unknown command 'rpe' (did you mean 'rep'? type help)");
    EXPECT_EQ(console::execute("xyzzy").error, "unknown command 'xyzzy' (type help)");
}

// AC5: a game command takes a built-in's name (one warning) and gives it back when it goes; R7
// replaces the refusal of a built-in's name
TEST_F(ConsoleCommands, GameCommandShadowsBuiltInAndUnshadows){
    LogCapture log;
    Recorder scene;
    ASSERT_TRUE(addRecorded("scene", {consoleArg("level", ArgType::String)}, scene));
    ASSERT_TRUE(addRecorded("scene", {consoleArg("level", ArgType::String)}, scene)) << "replaced";
    EXPECT_EQ(log.count(D_LOG_WARN, "console: 'scene' now runs the game's command; the built-in returns when it is removed"), 1u);
    EXPECT_TRUE(console::execute("scene two").ok());
    EXPECT_EQ(scene.runs, 1);
    EXPECT_EQ(scene.args[0].text, "two");
    ASSERT_NE(console::find("scene"), nullptr);
    EXPECT_FALSE(console::find("scene")->builtIn);
    size_t listed = 0;
    for (const CommandSpec* spec : console::list()) listed += spec->name == "scene" ? 1 : 0;
    EXPECT_EQ(listed, 1u) << "the shadowed built-in is not listed";

    console::remove("scene");
    ASSERT_NE(console::find("scene"), nullptr);
    EXPECT_TRUE(console::find("scene")->builtIn) << "the built-in is back";
    const Result builtIn = console::execute("scene");
    EXPECT_EQ(builtIn.status, Status::Usage);
    EXPECT_EQ(builtIn.usage, "scene <name...>");

    std::string error;
    EXPECT_FALSE(addRecorded("help", {}, scene, false, {}, &error)) << "help is never shadowed";
    EXPECT_NE(error.find("help"), std::string::npos);
    EXPECT_TRUE(console::find("help")->builtIn);
}

// AC6: help lists, describes one command, filters by a prefix
TEST_F(ConsoleCommands, HelpListsAndDescribes){
    Recorder give, alpha, apple;
    addGive(give);
    ASSERT_TRUE(addRecorded("alpha", {}, alpha));
    ASSERT_TRUE(addRecorded("apple", {}, apple));

    Result all = console::execute("help");
    ASSERT_TRUE(all.ok());
    EXPECT_NE(std::find(all.lines.begin(), all.lines.end(), "give - adds an item [g] (cheat)"), all.lines.end());
    ASSERT_TRUE(all.value.is_array());
    EXPECT_EQ(all.value.size(), all.lines.size());
    bool found = false;
    for (const nlohmann::json& entry : all.value){
        if (entry["name"] != "give") continue;
        found = true;
        EXPECT_EQ(entry["usage"], "give <item> [count=1]");
        EXPECT_EQ(entry["aliases"], (nlohmann::json{"g"}));
        EXPECT_EQ(entry["cheat"], true);
        EXPECT_EQ(entry["builtIn"], false);
        EXPECT_EQ(entry["args"][1], (nlohmann::json{{"name", "count"}, {"type", "int"}, {"optional", true}, {"default", "1"}, {"min", 1.0}, {"max", 999.0}}));
    }
    EXPECT_TRUE(found);
    EXPECT_EQ(all.value[0]["name"], "alpha") << "sorted by name";

    const Result one = console::execute("help g");
    ASSERT_TRUE(one.ok());
    EXPECT_EQ(one.lines, (std::vector<std::string>{"give - adds an item [g] (cheat)", "Usage: give <item> [count=1]",
                                                  "  item: enum (gold, gem, key)", "  count: int 1..999, optional, default 1"}));
    EXPECT_EQ(one.value["name"], "give");

    const Result filtered = console::execute("help a*");
    EXPECT_EQ(filtered.lines, (std::vector<std::string>{"alpha", "apple"}));
    EXPECT_EQ(filtered.value.size(), 2u);

    const Result missing = console::execute("help gvie");
    EXPECT_EQ(missing.status, Status::Failed);
    EXPECT_EQ(missing.error, "no command 'gvie' (did you mean 'give'?)");
}

// AC7: names, enum, bool, GameObjects (20, sorted), a custom function, the space, the cap of 50
TEST_F(ConsoleCommands, CompletionOfNamesArgsAndCustom){
    Recorder give, flag, tp, many;
    addGive(give);
    ASSERT_TRUE(addRecorded("flag", {consoleArg("on", ArgType::Bool)}, flag));
    ASSERT_TRUE(addRecorded("tp", {consoleArg("target", ArgType::GameObject)}, tp));

    Completion c = console::complete("tim", 3);
    EXPECT_EQ(c.candidates, (std::vector<std::string>{"timescale"}));
    EXPECT_EQ(c.replacement, "timescale ") << "one candidate: a space after it";
    EXPECT_EQ(c.start, 0u);

    c = console::complete("give g", 6);
    EXPECT_EQ(c.candidates, (std::vector<std::string>{"gem", "gold"}));
    EXPECT_EQ(c.replacement, "g");
    EXPECT_EQ(c.start, 5u);
    c = console::complete("give g extra", 6);
    EXPECT_EQ(c.candidates, (std::vector<std::string>{"gem", "gold"})) << "the word at the cursor";
    c = console::complete("give ", 5);
    EXPECT_EQ(c.candidates, (std::vector<std::string>{"gem", "gold", "key"}));
    EXPECT_EQ(c.replacement, "");

    c = console::complete("flag o", 6);
    EXPECT_EQ(c.candidates, (std::vector<std::string>{"off", "on"}));
    EXPECT_EQ(c.replacement, "o");
    EXPECT_TRUE(console::complete("give gold ", 10).candidates.empty()) << "an int completes nothing";

    Scene scene;
    for (int i = 29; i >= 0; i--){
        const Entity enemy = test::makeTransformEntity(scene);
        scene.setEntityName(enemy, (i < 10 ? "Enemy0" : "Enemy") + std::to_string(i));
    }
    const Entity hero = test::makeTransformEntity(scene);
    scene.setEntityName(hero, "Hero");
    const Entity a = test::makeTransformEntity(scene);
    scene.setEntityName(a, "A");
    const Entity b = test::makeTransformEntity(scene);
    scene.setEntityName(b, "B");
    scene.setEntityName(test::makeTransformEntity(scene, a), "Twin");
    scene.setEntityName(test::makeTransformEntity(scene, b), "Twin");
    Engine::setScene(&scene);
    c = console::complete("tp E", 4);
    ASSERT_EQ(c.candidates.size(), 20u);
    EXPECT_EQ(c.candidates.front(), "Enemy00");
    EXPECT_EQ(c.candidates.back(), "Enemy19");
    EXPECT_EQ(c.replacement, "Enemy");
    EXPECT_EQ(console::complete("tp h", 4).replacement, "Hero ");
    EXPECT_EQ(console::complete("tp T", 4).candidates, (std::vector<std::string>{"/A/Twin", "/B/Twin"})) << "a shared name by its paths";

    CommandSpec pick;
    pick.name = "pick";
    pick.args = {consoleArg("first", ArgType::String), consoleArg("fruit", ArgType::String)};
    int askedIndex = -1;
    std::vector<std::string> askedWords;
    pick.complete = [&askedIndex, &askedWords](int argIndex, const std::string&, const std::vector<std::string>& words){
        askedIndex = argIndex;
        askedWords = words;
        return std::vector<std::string>{"banana", "apricot", "apple"};
    };
    pick.run = [](Call&){};
    ASSERT_TRUE(console::add(pick));
    c = console::complete("pick x ap", 9);
    EXPECT_EQ(c.candidates, (std::vector<std::string>{"apple", "apricot"}));
    EXPECT_EQ(c.replacement, "ap");
    EXPECT_EQ(askedIndex, 1);
    EXPECT_EQ(askedWords, (std::vector<std::string>{"x"}));

    for (int i = 0; i < 60; i++) {
        ASSERT_TRUE(addRecorded("zz" + std::to_string(100 + i), {}, many));
    }
    c = console::complete("zz", 2);
    EXPECT_EQ(c.candidates.size(), 50u);
    EXPECT_EQ(c.candidates.front(), "zz100");
    EXPECT_EQ(c.replacement, "zz1");
}

// AC8: a failing cheat sets nothing; the first ok one sets the flag and fires once
TEST_F(ConsoleCommands, CheatFlagAndEvent){
    std::vector<std::string> fired;
    Events::onCheatUsed.add("console-test", std::function<void(const std::string&)>([&fired](const std::string& name){ fired.push_back(name); }));
    CommandSpec boost;
    boost.name = "boost";
    boost.cheat = true;
    boost.maxArgs = 1;
    boost.run = [](Call& call){
        if (!call.words().empty() && call.words()[0] == "bad")
            call.fail("bad boost");
    };
    ASSERT_TRUE(console::add(boost));
    CommandSpec plain;
    plain.name = "plain";
    plain.run = [](Call&){};
    ASSERT_TRUE(console::add(plain));

    EXPECT_FALSE(console::execute("boost bad").ok());
    EXPECT_FALSE(console::execute("boost a b").ok()) << "a usage error";
    EXPECT_FALSE(console::cheatsUsed());
    EXPECT_TRUE(fired.empty());
    EXPECT_TRUE(console::execute("plain").ok());
    EXPECT_FALSE(console::cheatsUsed()) << "not a cheat";

    const Result r = console::execute("boost");
    EXPECT_TRUE(r.cheat);
    EXPECT_TRUE(console::cheatsUsed());
    console::execute("boost");
    EXPECT_EQ(fired, (std::vector<std::string>{"boost"})) << "once";
    console::resetCheatsUsed();
    EXPECT_FALSE(console::cheatsUsed());
    console::execute("plain");
    EXPECT_FALSE(console::cheatsUsed());
    console::execute("boost");
    EXPECT_EQ(fired.size(), 2u) << "a new game fires again";
    console::endSession();
    EXPECT_FALSE(console::cheatsUsed()) << "Play stop clears it";
}

// AC9: with commands off, the overlay, agents and --command get `disabled`; the game's code runs
TEST_F(ConsoleCommands, GateBlocksSourcesNotGameCode){
    int runs = 0;
    CommandSpec spec;
    spec.name = "plain";
    spec.run = [&runs](Call&){ runs++; };
    ASSERT_TRUE(console::add(spec));
    console::setCommandsEnabled(false);
    for (Source source : {Source::Overlay, Source::Agent, Source::LaunchOption}){
        const Result r = console::execute("plain", source);
        EXPECT_EQ(r.status, Status::Disabled);
        EXPECT_EQ(r.error, "Console commands are off in this build (Project Settings > Debug > Console Commands).");
    }
    EXPECT_EQ(runs, 0);
    EXPECT_TRUE(console::execute("plain", Source::Game).ok());
    EXPECT_TRUE(DebugOverlay::executeCommand("plain").ok()) << "the game's scripts and C++";
    EXPECT_EQ(runs, 2);
    console::setCommandsEnabled(true);
    EXPECT_TRUE(console::execute("plain", Source::Agent).ok());

    // DebugOverlay::configure sets the gate (Project Settings > Debug > Console Commands)
    DebugOverlaySettings settings;
    settings.commands = false;
    DebugOverlay::configure(settings);
    EXPECT_FALSE(console::commandsEnabled());
    settings.commands = true;
    DebugOverlay::updateSettings(settings);
    EXPECT_TRUE(console::commandsEnabled());
    DebugOverlay::shutdown();
}

// AC10: depth 5 fails; a command that removes itself finishes; main thread only
TEST_F(ConsoleCommands, NestingLimitAndSelfRemoval){
    int runs = 0;
    Result innermost;
    CommandSpec nest;
    nest.name = "nest";
    nest.run = [&runs, &innermost](Call&){
        runs++;
        const Result inner = console::execute("nest");
        if (inner.status != Status::Ok)
            innermost = inner;
    };
    ASSERT_TRUE(console::add(nest));
    EXPECT_TRUE(console::execute("nest").ok());
    EXPECT_EQ(runs, 4);
    EXPECT_EQ(innermost.status, Status::Failed);
    EXPECT_NE(innermost.error.find("nested too deep"), std::string::npos) << innermost.error;
    EXPECT_TRUE(console::execute("nest").ok()) << "the depth went back to 0";
    EXPECT_EQ(runs, 8);

    CommandSpec once;
    once.name = "once";
    once.run = [](Call& call){
        console::remove("once");
        call.print("still here");
    };
    ASSERT_TRUE(console::add(once));
    const Result r = console::execute("once");
    EXPECT_TRUE(r.ok());
    EXPECT_EQ(r.lines, (std::vector<std::string>{"still here"}));
    EXPECT_EQ(console::find("once"), nullptr);

    Result elsewhere;
    std::thread([&elsewhere](){ elsewhere = console::execute("help"); }).join();
    EXPECT_EQ(elsewhere.status, Status::Error);
    EXPECT_EQ(elsewhere.error, "main thread only");
}

// AC11 (R22): nothing is allocated by what runs every frame or at start while no command exists
TEST_F(ConsoleCommands, NothingAllocatedUntilFirstUse){
    ASSERT_FALSE(console::isAllocated());
    // (the overlay's own state is made by its first use, whatever ran before this test)
    DebugOverlay::isEnabled();
    const DebugOverlaySettings settings;
    const std::string absent = "absent";
    const testsupport::ThreadAllocationCount allocations;
    // the start: the generated init's configure sets the gate; then frames with the overlay off
    // (the per-frame hooks), and the session's end (Play stop)
    console::setCommandsEnabled(settings.commands);
    bool anything = console::commandsEnabled() || console::cheatsUsed();
    for (int frame = 0; frame < 100; frame++){
        if (DebugOverlay::needsUpdate())
            DebugOverlay::update(1.0 / 60.0);
        DebugOverlay::handleKey(0, 0, true, false);
        anything = anything || console::cheatsUsed();
    }
    console::removeByTag(absent);
    console::remove(absent);
    console::removeOwned();
    console::endSession();
    const uint64_t counted = allocations.count();
    EXPECT_FALSE(anything);
    EXPECT_FALSE(console::isAllocated()) << "no registry before the first registration or execution";
    if (testsupport::countsAllocations()){
        EXPECT_EQ(counted, 0u);
    }
    console::list();
    EXPECT_TRUE(console::isAllocated()) << "the first use builds it (the built-ins)";
}

// ---------------------------------------------------------------- console variables

namespace {

    class ConsoleVariables : public ConsoleCommands {};

    VariableSpec floatVariable(const char* name, const char* defaultValue, double min, double max){
        VariableSpec spec;
        spec.name = name;
        spec.type = ArgType::Float;
        spec.defaultValue = defaultValue;
        spec.min = min;
        spec.max = max;
        return spec;
    }

}

// console-variables AC1 (R2, R3): the bare name reads; a set parses, clamps and says so
TEST_F(ConsoleVariables, BareNameReadsSetClampsAndSaysSo){
    VariableSpec jump = floatVariable("player.jump", "4", 1, 20);
    jump.description = "jump height in m";
    ASSERT_TRUE(console::addVariable(jump));

    Result read = console::execute("player.jump", Source::Agent);
    ASSERT_TRUE(read.ok()) << read.error;
    EXPECT_EQ(read.lines, (std::vector<std::string>{"player.jump = 4 (default 4, float 1..20) - jump height in m"}));
    EXPECT_EQ(read.value["value"], 4.0);
    EXPECT_EQ(read.value["default"], 4.0);
    EXPECT_EQ(read.value["min"], 1.0);
    EXPECT_EQ(read.value["max"], 20.0);
    EXPECT_EQ(read.value["type"], "float");

    Result set = console::execute("player.jump 6.5", Source::Agent);
    ASSERT_TRUE(set.ok());
    EXPECT_EQ(set.lines, (std::vector<std::string>{"player.jump = 6.5"}));
    EXPECT_EQ(set.value["previous"], 4.0);
    EXPECT_EQ(set.value["clamped"], false);
    EXPECT_EQ(console::variable("player.jump")->f, 6.5);

    set = console::execute("player.jump 25", Source::Agent);
    ASSERT_TRUE(set.ok());
    EXPECT_EQ(set.lines, (std::vector<std::string>{"player.jump = 20 (clamped: 25 is above max 20)"}));
    EXPECT_EQ(set.value["clamped"], true);
    EXPECT_EQ(set.value["value"], 20.0);
    EXPECT_EQ(console::clampHint(console::resultJson(set)), "player.jump was clamped to 20 (range 1..20): help player.jump shows its range");
    set = console::execute("player.jump -3", Source::Agent);
    EXPECT_EQ(set.lines, (std::vector<std::string>{"player.jump = 1 (clamped: -3 is below min 1)"}));
    EXPECT_EQ(console::clampHint(console::resultJson(console::execute("player.jump 2"))), "") << "not clamped: no hint";

    const Result bad = console::execute("player.jump lots", Source::Agent);
    EXPECT_EQ(bad.status, Status::Usage);
    EXPECT_EQ(usageError(bad), "player.jump: value must be a number (got \"lots\"). Usage: player.jump [value]");
    EXPECT_EQ(console::execute("player.jump 1 2").status, Status::Usage) << "one value";
    EXPECT_EQ(console::variable("player.jump")->f, 2.0) << "a refused value changes nothing";

    VariableSpec count;
    count.name = "spawn.count";
    count.type = ArgType::Int;
    count.defaultValue = "3";
    count.min = 0;
    count.max = 10;
    ASSERT_TRUE(console::addVariable(count));
    EXPECT_EQ(console::execute("spawn.count 0x20").lines, (std::vector<std::string>{"spawn.count = 10 (clamped: 0x20 is above max 10)"}));
    EXPECT_EQ(console::variable("spawn.count")->i, 10);

    VariableSpec quality;
    quality.name = "gfx.quality";
    quality.type = ArgType::Enum;
    quality.choices = {"low", "medium", "high"};
    ASSERT_TRUE(console::addVariable(quality));
    EXPECT_EQ(console::variable("gfx.quality")->text, "low") << "the first choice by default";
    EXPECT_EQ(console::execute("gfx.quality hi").lines, (std::vector<std::string>{"gfx.quality = high"})) << "a unique prefix";
    EXPECT_EQ(console::execute("gfx.quality ultra").status, Status::Usage);

    VariableSpec spawn;
    spawn.name = "spawn.at";
    spawn.type = ArgType::Vector3;
    ASSERT_TRUE(console::addVariable(spawn));
    EXPECT_EQ(console::execute("spawn.at 1,0,-2.5").lines, (std::vector<std::string>{"spawn.at = 1,0,-2.5"}));
    EXPECT_EQ(console::variable("spawn.at")->v.z, -2.5f);

    VariableSpec title;
    title.name = "hud.title";
    title.type = ArgType::String;
    title.defaultValue = "Hello";
    ASSERT_TRUE(console::addVariable(title));
    EXPECT_EQ(console::execute("hud.title Good morning all").lines, (std::vector<std::string>{"hud.title = Good morning all"})) << "the rest of the line";
    EXPECT_EQ(console::execute("hud.title \"quoted \\\" word\"").lines, (std::vector<std::string>{"hud.title = quoted \" word"}));
    EXPECT_EQ(console::setVariable("hud.title", "a \"b\" c").lines, (std::vector<std::string>{"hud.title = a \"b\" c"}));
    EXPECT_TRUE(console::setVariable("player.jump", "3").ok()) << "the game's own call";
    EXPECT_EQ(console::variable("player.jump")->f, 3.0);
    EXPECT_EQ(console::variable("no.such"), nullptr);
}

// console-variables AC2 (R1): the registry's name rules; a replaced variable keeps its value
TEST_F(ConsoleVariables, RegistrationRulesAndReplaceKeepsValue){
    LogCapture log;
    Recorder give;
    addGive(give);
    std::string error;
    EXPECT_FALSE(console::addVariable(floatVariable("g", "0", 0, 1), &error)) << "an alias of give";
    EXPECT_EQ(error, "'g' is taken by 'give' (an alias)");
    // a command's name refuses a variable, and a variable's name a command (both directions)
    EXPECT_FALSE(console::addVariable(floatVariable("give", "0", 0, 1), &error));
    EXPECT_EQ(error, "'give' is taken by the command 'give' (remove it first)");
    ASSERT_NE(console::find("give"), nullptr);
    EXPECT_EQ(console::find("give")->variable, nullptr) << "the command stays";
    ASSERT_TRUE(console::addVariable(floatVariable("held", "0", 0, 1)));
    console::execute("held 0.5");
    Recorder held;
    EXPECT_FALSE(addRecorded("held", {}, held, false, {}, &error));
    EXPECT_EQ(error, "'held' is taken by the variable 'held' (remove it first)");
    EXPECT_EQ(console::variable("held")->f, 0.5) << "the variable and its value stay";
    console::remove("held");
    EXPECT_FALSE(console::addVariable(floatVariable("Bad Name", "0", 0, 1), &error));
    EXPECT_FALSE(console::addVariable(floatVariable("speed", "30", 0, 10), &error)) << "a default out of range";
    EXPECT_EQ(error, "'speed': the default value must be a number from 0 to 10 (got \"30\").");
    EXPECT_FALSE(console::addVariable(floatVariable("speed", "1", 5, 2), &error));
    VariableSpec mode;
    mode.name = "mode";
    mode.type = ArgType::Enum;
    EXPECT_FALSE(console::addVariable(mode, &error)) << "an enum needs choices";
    mode.choices = {"a", "b"};
    mode.defaultValue = "c";
    EXPECT_FALSE(console::addVariable(mode, &error)) << "a default that is not a choice";
    VariableSpec target;
    target.name = "target";
    target.type = ArgType::GameObject;
    EXPECT_FALSE(console::addVariable(target, &error));
    EXPECT_GE(log.count(D_LOG_ERROR, "DebugOverlay.addVariable:"), 5u);

    VariableSpec speed = floatVariable("speed", "1", 0, 10);
    speed.ownerTag = "_42_";
    ASSERT_TRUE(console::addVariable(speed));
    const uint64_t added = console::generation();
    ASSERT_TRUE(console::execute("speed 7").ok());
    ASSERT_TRUE(console::addVariable(speed)) << "a reloaded script adds it again";
    EXPECT_EQ(console::variable("speed")->f, 7.0) << "the tuned value stays";
    EXPECT_GT(console::generation(), added);
    speed.max = 5;
    ASSERT_TRUE(console::addVariable(speed));
    EXPECT_EQ(console::variable("speed")->f, 1.0) << "a value the new range refuses goes back to the default";
    EXPECT_EQ(console::variables().size(), 1u);
    console::removeByTag("_42_");
    EXPECT_EQ(console::variable("speed"), nullptr) << "it goes with its owner";
    EXPECT_TRUE(console::variables().empty());
}

// console-variables AC3 (R5-R8)
TEST_F(ConsoleVariables, FindDifferencesResetToggle){
    VariableSpec jump = floatVariable("player.jump", "4", 1, 20);
    jump.description = "jump height";
    ASSERT_TRUE(console::addVariable(jump));
    ASSERT_TRUE(console::addVariable(floatVariable("player.speed", "5", 0, 50)));
    VariableSpec god;
    god.name = "cheat.god";
    god.type = ArgType::Bool;
    god.description = "nothing hurts the player";
    ASSERT_TRUE(console::addVariable(god));
    VariableSpec quality;
    quality.name = "gfx.quality";
    quality.type = ArgType::Enum;
    quality.choices = {"low", "medium", "high"};
    ASSERT_TRUE(console::addVariable(quality));

    Result r = console::execute("find HEIGHT");
    EXPECT_EQ(r.lines, (std::vector<std::string>{"player.jump = 4 - jump height (variable)"}));
    r = console::execute("find hurts");
    EXPECT_EQ(r.lines, (std::vector<std::string>{"cheat.god = false - nothing hurts the player (variable)"})) << "descriptions too";
    r = console::execute("find scene");
    EXPECT_EQ(r.value.size(), 1u) << "commands too: " << r.value.dump();
    r = console::execute("find nothing-like-it");
    EXPECT_TRUE(r.ok());
    EXPECT_EQ(r.lines, (std::vector<std::string>{"no command or variable matches 'nothing-like-it'"}));

    r = console::execute("differences");
    EXPECT_EQ(r.lines, (std::vector<std::string>{"every variable has its default"}));
    console::execute("player.jump 9");
    console::execute("player.speed 7");
    console::execute("gfx.quality high");
    r = console::execute("differences");
    EXPECT_EQ(r.lines, (std::vector<std::string>{"gfx.quality = high (default low)", "player.jump = 9 (default 4)", "player.speed = 7 (default 5)"}));
    EXPECT_EQ(r.value[1], (nlohmann::json{{"name", "player.jump"}, {"value", 9.0}, {"default", 4.0}, {"cheat", false}}));

    r = console::execute("reset player.jump");
    EXPECT_EQ(r.lines, (std::vector<std::string>{"player.jump = 4"}));
    console::execute("player.jump 9");
    r = console::execute("reset player.*");
    EXPECT_EQ(r.lines, (std::vector<std::string>{"reset 2 of 2 variables"}));
    EXPECT_EQ(r.value, (nlohmann::json{"player.jump", "player.speed"}));
    EXPECT_EQ(console::variable("player.speed")->f, 5.0);
    r = console::execute("reset player.jmup");
    EXPECT_EQ(r.status, Status::Failed);
    EXPECT_EQ(r.error, "no variable 'player.jmup' (did you mean 'player.jump'?)");
    EXPECT_EQ(console::execute("reset nope*").status, Status::Failed);
    console::execute("reset *");
    EXPECT_EQ(console::execute("differences").lines, (std::vector<std::string>{"every variable has its default"}));

    EXPECT_EQ(console::execute("toggle cheat.god").lines, (std::vector<std::string>{"cheat.god = true"}));
    EXPECT_TRUE(console::variable("cheat.god")->b);
    console::execute("toggle cheat.god");
    EXPECT_FALSE(console::variable("cheat.god")->b);
    EXPECT_EQ(console::execute("toggle gfx.quality").lines, (std::vector<std::string>{"gfx.quality = medium"}));
    console::execute("toggle gfx.quality");
    EXPECT_EQ(console::execute("toggle gfx.quality").lines, (std::vector<std::string>{"gfx.quality = low"})) << "it wraps";
    EXPECT_EQ(console::execute("toggle player.speed 1 2 4").lines, (std::vector<std::string>{"player.speed = 1"})) << "not in the list: the first";
    EXPECT_EQ(console::execute("toggle player.speed 1 2 4").lines, (std::vector<std::string>{"player.speed = 2"}));
    console::execute("toggle player.speed 1 2 4");
    EXPECT_EQ(console::execute("toggle player.speed 1 2 4").lines, (std::vector<std::string>{"player.speed = 1"}));
    EXPECT_EQ(console::execute("toggle player.speed").status, Status::Usage) << "a float needs values";
    EXPECT_EQ(console::execute("toggle player.speed 1 x").status, Status::Usage);
    EXPECT_EQ(console::execute("toggle nope").status, Status::Failed);
}

// console-variables AC4 (R3, R7): the callback gets the value and the one before, once, after the store
TEST_F(ConsoleVariables, ChangeCallbackOnceAfterStore){
    std::vector<std::pair<double, double>> calls;
    double storedWhenCalled = 0.0;
    VariableSpec jump = floatVariable("player.jump", "4", 1, 20);
    jump.onChanged = [&calls, &storedWhenCalled](const ArgValue& value, const ArgValue& previous){
        calls.push_back({value.f, previous.f});
        storedWhenCalled = console::variable("player.jump")->f;
    };
    ASSERT_TRUE(console::addVariable(jump));
    console::execute("player.jump 8");
    EXPECT_EQ(calls, (std::vector<std::pair<double, double>>{{8.0, 4.0}}));
    EXPECT_EQ(storedWhenCalled, 8.0);
    console::execute("player.jump 8");
    console::execute("player.jump");
    EXPECT_EQ(calls.size(), 1u) << "no change, no call";
    console::execute("player.jump 99");
    console::execute("reset player.jump");
    EXPECT_EQ(calls, (std::vector<std::pair<double, double>>{{8.0, 4.0}, {20.0, 8.0}, {4.0, 20.0}}));
}

// console-variables AC5 (R3, R8, R10): cheats count when they change something; they revert when
// the gate turns off and when the session ends; the others keep their values
TEST_F(ConsoleVariables, CheatVariablesRevertAndCount){
    int reverted = 0;
    VariableSpec god;
    god.name = "cheat.god";
    god.type = ArgType::Bool;
    god.cheat = true;
    god.onChanged = [&reverted](const ArgValue& value, const ArgValue&){ reverted += value.b ? 0 : 1; };
    ASSERT_TRUE(console::addVariable(god));
    ASSERT_TRUE(console::addVariable(floatVariable("player.speed", "5", 0, 50)));

    Result r = console::execute("cheat.god", Source::Overlay);
    EXPECT_TRUE(r.ok());
    EXPECT_FALSE(r.cheat);
    EXPECT_FALSE(console::cheatsUsed()) << "a read is not a cheat";
    console::execute("cheat.god false", Source::Overlay);
    EXPECT_FALSE(console::cheatsUsed()) << "a set to the same value changes nothing";
    r = console::execute("cheat.god on", Source::Overlay);
    EXPECT_TRUE(r.cheat);
    EXPECT_TRUE(console::cheatsUsed());
    console::resetCheatsUsed();
    console::execute("toggle cheat.god");
    EXPECT_TRUE(console::cheatsUsed()) << "toggling a cheat variable is a cheat";
    console::execute("reset cheat.god");
    console::resetCheatsUsed();
    console::execute("cheat.god on");
    console::execute("player.speed 9");

    console::setCommandsEnabled(false);
    EXPECT_FALSE(console::variable("cheat.god")->b) << "the gate off reverts the cheats";
    EXPECT_EQ(console::variable("player.speed")->f, 9.0) << "a plain variable stays";
    EXPECT_EQ(reverted, 2);
    console::setCommandsEnabled(true);
    console::execute("cheat.god on");
    console::endSession();
    EXPECT_FALSE(console::variable("cheat.god")->b) << "Play stop reverts them";
    EXPECT_EQ(reverted, 3);
    EXPECT_EQ(console::variable("player.speed")->f, 9.0);
}

// console-variables AC6 (R9): help lists and describes variables; completion of names and values
TEST_F(ConsoleVariables, HelpAndCompletion){
    VariableSpec god;
    god.name = "cheat.god";
    god.type = ArgType::Bool;
    god.cheat = true;
    ASSERT_TRUE(console::addVariable(god));
    VariableSpec quality;
    quality.name = "gfx.quality";
    quality.type = ArgType::Enum;
    quality.choices = {"low", "medium", "high"};
    ASSERT_TRUE(console::addVariable(quality));

    Result all = console::execute("help");
    EXPECT_NE(std::find(all.lines.begin(), all.lines.end(), "cheat.god = false (variable, cheat)"), all.lines.end());
    for (const char* builtIn : {"find", "differences", "reset", "toggle"}){
        EXPECT_NE(console::find(builtIn), nullptr) << builtIn;
    }
    const Result one = console::execute("help gfx.quality");
    EXPECT_EQ(one.lines, (std::vector<std::string>{"gfx.quality = low (variable)", "Usage: gfx.quality [value]",
                                                  "  gfx.quality = low (default low, enum (low, medium, high))"}));
    EXPECT_EQ(one.value["variable"]["choices"], (nlohmann::json{"low", "medium", "high"}));
    EXPECT_EQ(one.value["variable"]["value"], "low");

    EXPECT_EQ(console::complete("gfx.q", 5).replacement, "gfx.quality ");
    EXPECT_EQ(console::complete("gfx.quality m", 13).candidates, (std::vector<std::string>{"medium"}));
    EXPECT_EQ(console::complete("cheat.god o", 11).candidates, (std::vector<std::string>{"off", "on"}));
    EXPECT_EQ(console::complete("reset g", 7).candidates, (std::vector<std::string>{"gfx.quality"}));
    EXPECT_EQ(console::complete("toggle ", 7).candidates, (std::vector<std::string>{"cheat.god", "gfx.quality"}));
}

}  // namespace ConsoleCommandsTest_cpp
