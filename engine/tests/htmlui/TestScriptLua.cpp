// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Lua element API (phase 1 §3.9.5): every UIElement/UIDocument property and method,
// classList/style/dataset, listeners (duplicates, once, capture, removal, Lua refs), events,
// dead handles raising, the detached pool under the garbage collector.

#include "TestScriptCommon.h"

#include "HtmlUIPrewarm.h"
#include "RmlFontEngine.h"
#include "compat/PerfFixtures.h"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Input.h>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    class ScriptLuaTest : public ScriptTest {};

    // S93 R15: the arcade shell, whose pause panel is display: none
    class ScriptLua : public ScriptTest {
    protected:
        const char* documentFile() const override { return "arcade-shell/shell.html"; }
    };

    bool endsWith(const std::string& text, const std::string& end){
        return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
    }

}

TEST_F(ScriptLuaTest, ElementProperties){
    EXPECT_LUA(R"(
        local list = doc:getElementById("list")
        assert(list and list:isValid())
        assert(list.id == "list" and list.tagName == "div")
        assert(list.childElementCount == 3)
        local children = list.children
        assert(#children == 3 and children[1].id == "i1" and children[3].id == "i3")
        assert(list.firstElementChild.id == "i1" and list.lastElementChild.id == "i3")
        local i2 = doc:getElementById("i2")
        assert(i2.previousElementSibling.id == "i1" and i2.nextElementSibling.id == "i3")
        assert(i2.parentElement == list)
        assert(doc:getElementById("i3").nextElementSibling == nil)
        assert(doc:getElementById("missing") == nil)

        local outer = doc:getElementById("outer")
        assert(outer.className == "a b")
        outer.className = "x"
        assert(outer.className == "x")
        outer.id = "outer2"
        assert(doc:getElementById("outer2") == outer)

        local label = doc:getElementById("label")
        assert(label.textContent == "Button")
        label.textContent = "<i>Go</i>"
        assert(label.textContent == "<i>Go</i>")
        list.innerHTML = '<div id="n1">new</div>'
        assert(list.childElementCount == 1 and doc:getElementById("n1").textContent == "new")
        assert(string.find(list.innerHTML, "n1"))

        local text = doc:getElementById("text")
        assert(text.value == "hello")
        text.value = "typed"
        assert(text.value == "typed")
        local check = doc:getElementById("check")
        assert(check.checked == false)
        check.checked = true
        assert(check.checked == true)
        assert(text.disabled == false)
        text.disabled = true
        assert(text.disabled == true and text:hasAttribute("disabled"))

        local scroller = doc:getElementById("scroller")
        assert(scroller.clientHeight == 50 and scroller.scrollHeight >= 400)
        scroller.scrollTop = 100
        assert(scroller.scrollTop == 100)
        scroller.scrollLeft = 0
        assert(scroller.scrollLeft == 0 and scroller.scrollWidth > 0 and scroller.clientWidth > 0)

        local btn = doc:getElementById("btn")
        assert(btn.offsetLeft == 300 and btn.offsetTop == 20 and btn.offsetWidth == 100 and btn.offsetHeight == 40)
        local r = btn:getBoundingClientRect()
        assert(r.x == 300 and r.y == 20 and r.width == 100 and r.height == 40)
        assert(r.left == 300 and r.top == 20 and r.right == 400 and r.bottom == 60)
        assert(tostring(btn) == 'UIElement(div#btn)')
    )");
}

TEST_F(ScriptLuaTest, ElementMethods){
    EXPECT_LUA(R"(
        local outer = doc:getElementById("outer")
        assert(outer:getAttribute("title") == "T")
        assert(outer:getAttribute("nope") == nil)
        outer:setAttribute("title", "U")
        assert(outer:hasAttribute("title") and outer:getAttribute("title") == "U")
        outer:removeAttribute("title")
        assert(not outer:hasAttribute("title"))
        local attributes = outer:getAttributes()
        assert(attributes.id == "outer" and attributes["data-user-name"] == "ann")

        assert(doc:querySelector(".item").id == "i1")
        assert(#doc:querySelectorAll(".item") == 3)
        assert(doc:querySelector(".none") == nil)
        assert(outer:querySelector("#i2").id == "i2")
        assert(#outer:querySelectorAll(".item") == 3)
        local i3 = doc:getElementById("i3")
        assert(i3:matches(".item") and not i3:matches("#btn"))
        assert(i3:closest(".item") == i3 and i3:closest("#outer") == outer and i3:closest("#btn") == nil)
        assert(outer:contains(i3) and not i3:contains(outer))

        local list = doc:getElementById("list")
        local made = doc:createElement("div")
        made.id = "made"
        assert(made.parentElement == nil)
        assert(list:appendChild(made) == made)
        assert(list.lastElementChild == made)
        list:insertBefore(made, doc:getElementById("i1"))
        assert(list.firstElementChild == made)
        list:insertBefore(made, nil)
        assert(list.lastElementChild == made)
        local removed = list:removeChild(doc:getElementById("i2"))
        assert(removed.id == "i2" and removed.parentElement == nil and removed:isValid())
        list:appendChild(removed)
        assert(list.lastElementChild.id == "i2")
        local old = list:replaceChild(doc:createElement("p"), doc:getElementById("i1"))
        assert(old.id == "i1" and list.firstElementChild.tagName == "p")
        made:remove()
        assert(doc:getElementById("made") == nil and made:isValid())
        local deep = outer:cloneNode(true)
        local shallow = outer:cloneNode()
        assert(deep.childElementCount > 0 and shallow.childElementCount == 0)
        local text = doc:createTextNode("words")
        assert(text.textContent == "words")

        local input = doc:getElementById("text")
        input:focus()
        assert(input:isPseudoClassSet("focus"))
        input:blur()
        local clicked = 0
        local btn = doc:getElementById("btn")
        btn:addEventListener("click", function() clicked = clicked + 1 end)
        btn:click()
        assert(clicked == 1)

        local scroller = doc:getElementById("scroller")
        scroller:scrollTo(0, 20)
        assert(scroller.scrollTop == 20)
        scroller:scrollBy(0, 5)
        assert(scroller.scrollTop == 25)
        doc:getElementById("tall"):scrollIntoView()

        btn:setClass("on", true)
        assert(btn:hasClass("on"))
        assert(btn:setStyleProperty("width", "110px"))
        btn:removeStyleProperty("width")
        assert(btn:getBoundingBox().width == 100)
    )");
}

TEST_F(ScriptLuaTest, ClassListStyleDataset){
    EXPECT_LUA(R"(
        local outer = doc:getElementById("outer")
        local classes = outer.classList
        classes:add("c", "d")
        assert(classes:contains("c") and classes:contains("d") and classes:contains("a"))
        classes:remove("a", "c")
        assert(not classes:contains("a") and not classes:contains("c"))
        assert(classes:toggle("e") == true and classes:contains("e"))
        assert(classes:toggle("e") == false and not classes:contains("e"))
        assert(classes:toggle("e", true) == true and classes:toggle("e", true) == true)
        assert(classes:toggle("e", false) == false)

        local btn = doc:getElementById("btn")
        assert(btn.style.width == "100px")
        assert(btn.style["width"] == "100px")
        btn.style.backgroundColor = "#ff0000"
        assert(btn.style["background-color"] ~= "")
        btn.style["width"] = "120px"
        assert(btn.style:getPropertyValue("width") == "120px")
        btn.style:setProperty("height", "10px")
        assert(btn.style.height == "10px")
        assert(btn.style:removeProperty("height") == "10px")
        assert(btn.style.height == "40px")
        btn.style.width = nil
        assert(btn.style.width == "100px")
        btn.style.width = "130px"
        btn.style.width = ""
        assert(btn.style.width == "100px")

        assert(outer.dataset.userName == "ann")
        assert(outer.dataset.missing == nil)
        outer.dataset.gameScore = 12
        assert(outer:getAttribute("data-game-score") == "12")
        outer.dataset.gameScore = nil
        assert(not outer:hasAttribute("data-game-score"))
    )");
}

// #252: el.style, el.classList and el.dataset are one object per element: a read each frame
// makes no garbage (it made ~88 bytes a read), two reads are the same object, another element
// has its own, a handle of the same element (a second getElementById) gets the same one
TEST_F(ScriptLuaTest, StyleClassListDatasetMakeNoGarbage){
    EXPECT_LUA(R"(
        local btn = doc:getElementById("btn")
        local outer = doc:getElementById("outer")
        assert(rawequal(btn.style, btn.style) and rawequal(btn.classList, btn.classList) and rawequal(btn.dataset, btn.dataset))
        assert(rawequal(doc:getElementById("btn").style, btn.style), "every handle of the element")
        assert(not rawequal(outer.style, btn.style), "another element, another style")
        local function garbage(f)
            collectgarbage("collect")
            collectgarbage("stop")
            -- after the collect: a full collection shrinks the Lua stack and the call infos, which the
            -- first nested call regrows; the warm-up calls run where the measured ones do (inside the
            -- loop, `before` already on the stack), else the first measured call may double the stack
            local before
            for i = 1, 2 do f() end
            before = collectgarbage("count")
            for i = 1, 1000 do f() end
            local after = collectgarbage("count")
            collectgarbage("restart")
            return (after - before) * 1024
        end
        assert(garbage(function() local s = btn.style end) == 0, "el.style")
        assert(garbage(function() local c = btn.classList end) == 0, "el.classList")
        assert(garbage(function() local d = outer.dataset end) == 0, "el.dataset")
        assert(garbage(function() btn.style.width = "120px" end) == 0, "el.style.width = text")
        assert(btn.style.width == "120px")
    )");
    // the cache holds no element: a dropped element's proxy goes with the garbage
    EXPECT_LUA(R"(
        local made = doc:createElement("div")
        local style = made.style
        made, style = nil, nil
    )");
    update();
    EXPECT_LUA("collectgarbage(); collectgarbage()");
    update();
    EXPECT_EQ(HtmlUIElementRegistry::poolSize(), 0u);
}

TEST_F(ScriptLuaTest, DocumentApi){
    EXPECT_LUA(R"(
        local component = doc:getUIDocumentComponent()
        assert(component.filename == "p1/script_dom.rml" and component.enabled and component.loaded)
        component.onLoad = function() end
        assert(doc.loaded and doc:isLoaded())
        assert(doc.filename == "p1/script_dom.rml")
        assert(doc.title == "script dom")
        doc.title = "T2"
        assert(doc.title == "T2")
        assert(doc.body ~= nil and doc.body.tagName == "body")
        assert(doc.visible)
        doc:hide()
        assert(not doc.visible)
        doc:show()
        doc.sortOrder = 3
        assert(doc.sortOrder == 3)
        assert(doc:getTargetTexture() == nil)
        UIDocument.setDebuggerVisible(false)
        assert(UIDocument.isDebuggerVisible() == false)
        local heard = 0
        local function onClick(event) heard = heard + 1 end
        doc:addEventListener("click", onClick)
        doc:getElementById("btn"):click()
        doc:removeEventListener("click", onClick)
        doc:getElementById("btn"):click()
        assert(heard == 1)
    )");
}

TEST_F(ScriptLuaTest, Listeners){
    EXPECT_LUA(R"(
        log = {}
        local list = doc:getElementById("list")
        local i1 = doc:getElementById("i1")
        local function bubble(e) log[#log + 1] = "bubble" .. e.eventPhase end
        local function capture(e) log[#log + 1] = "capture" .. e.eventPhase end
        local function target(e)
            log[#log + 1] = "target" .. e.eventPhase
            assert(e.type == "click" and e.target == i1 and e.currentTarget == i1)
        end
        list:addEventListener("click", bubble)
        list:addEventListener("click", bubble)          -- a duplicate: ignored
        list:addEventListener("click", capture, true)
        list:addEventListener("click", capture, {capture = true})   -- duplicate too
        i1:addEventListener("click", target)
        i1:click()
        assert(table.concat(log, ",") == "capture1,target2,bubble3", table.concat(log, ","))

        log = {}
        list:removeEventListener("click", bubble)
        list:removeEventListener("click", capture)       -- the bubble one: not there
        i1:click()
        assert(table.concat(log, ",") == "capture1,target2", table.concat(log, ","))
        list:removeEventListener("click", capture, true)

        -- once
        log = {}
        i1:addEventListener("dblclick", function() log[#log + 1] = "once" end, {once = true})
        i1:dispatchEvent("dblclick")
        i1:dispatchEvent("dblclick")
        assert(#log == 1)

        -- stopPropagation / stopImmediatePropagation
        log = {}
        list:addEventListener("ping", function() log[#log + 1] = "list" end)
        i1:addEventListener("ping", function(e) log[#log + 1] = "a"; e:stopPropagation() end)
        i1:addEventListener("ping", function(e) log[#log + 1] = "b" end)
        i1:dispatchEvent("ping")
        assert(table.concat(log, ",") == "a,b", table.concat(log, ","))
        log = {}
        local i2 = doc:getElementById("i2")
        i2:addEventListener("pong", function(e) log[#log + 1] = "a"; e:stopImmediatePropagation() end)
        i2:addEventListener("pong", function(e) log[#log + 1] = "b" end)
        i2:dispatchEvent("pong")
        assert(table.concat(log, ",") == "a")

        -- a listener removing itself while it runs
        local count = 0
        local function selfRemoving(e)
            count = count + 1
            i2:removeEventListener("tick", selfRemoving)
        end
        i2:addEventListener("tick", selfRemoving)
        i2:dispatchEvent("tick")
        i2:dispatchEvent("tick")
        assert(count == 1)
    )");
    EXPECT_GT(HtmlUIScriptState::liveLuaRefs(), 0u);

    // errors in a listener go to the Console with a traceback, the dispatch goes on
    TestSystem::get().clearLogs();
    EXPECT_LUA(R"(
        local btn = doc:getElementById("btn")
        btn:addEventListener("click", function() error("boom") end)
        btn:click()
    )");
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_ERROR, "boom"), 1u);
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_ERROR, "stack traceback"), 1u);
    TestSystem::get().clearLogs();

    // bad arguments raise
    EXPECT_NE(lua(R"(doc:getElementById("btn"):addEventListener("click", 5))"), "");
    EXPECT_NE(lua(R"(doc:getElementById("btn"):addEventListener("click", function() end, "x"))"), "");
    // documents never get these: a warning, no error
    EXPECT_LUA(R"(doc:getElementById("btn"):addEventListener("contextmenu", function() end))");
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_WARN, "'contextmenu'"), 1u);
    TestSystem::get().clearLogs();

    // unloading the document frees every listener and its Lua reference
    ASSERT_TRUE(document->load("ecs/basic.rml"));
    update();
    EXPECT_EQ(HtmlUIScriptState::liveLuaRefs(), 0u);
}

TEST_F(ScriptLuaTest, EventFields){
    EXPECT_LUA(R"(
        result = {}
        local btn = doc:getElementById("btn")
        btn:addEventListener("mousedown", function(e)
            result[#result + 1] = e.button
            result.x, result.y = e.clientX, e.clientY
            result.ctrl, result.shift = e.ctrlKey, e.shiftKey
        end)
        local scroller = doc:getElementById("scroller")
        scroller:addEventListener("wheel", function(e) result.dy = e.deltaY; result.dx = e.deltaX end)
        local text = doc:getElementById("text")
        text:addEventListener("textinput", function(e) result.data = (result.data or "") .. e.data end)
        local list = doc:getElementById("list")
        list:addEventListener("custom", function(e)
            result.detail = e.detail
            assert(e.defaultPrevented == false)
            e:preventDefault()
            assert(e.defaultPrevented == true)
        end)
        result.notPrevented = list:dispatchEvent("custom", {points = 5, tags = {"a", "b"}})
        assert(result.notPrevented == false)
        assert(result.detail.points == 5 and result.detail.tags[2] == "b")
        assert(doc:getElementById("i1"):dispatchEvent("unheard") == true)
        text:addEventListener("keydown", function(e)
            result.keys = (result.keys or "") .. e.key .. "/" .. e.code .. "/" .. tostring(e["repeat"]) .. "/" .. tostring(e.keyCode == Input.KEY_B) .. ";"
        end)
        local kept
        list:addEventListener("keep", function(e) kept = e end)
        list:dispatchEvent("keep")
        assert(kept.type == "" and kept.target == nil and not kept:isValid())
    )");

    context()->ProcessMouseMove(350, 40, Rml::Input::KM_CTRL);
    context()->ProcessMouseButtonDown(1, Rml::Input::KM_CTRL | Rml::Input::KM_SHIFT);
    context()->ProcessMouseButtonUp(1, 0);
    context()->ProcessMouseButtonDown(2, 0);
    context()->ProcessMouseButtonUp(2, 0);
    context()->ProcessMouseMove(50, 225, 0);
    context()->ProcessMouseWheel(Rml::Vector2f(1.0f, -2.0f), 0);
    document->getElementById("text").focus();
    context()->ProcessTextInput("hé");
    context()->ProcessKeyDown(Rml::Input::KI_B, Rml::Input::KM_SHIFT);
    context()->ProcessKeyDown(Rml::Input::KI_B, Rml::Input::KM_SHIFT);
    context()->ProcessKeyUp(Rml::Input::KI_B, 0);

    EXPECT_LUA(R"(
        assert(result[1] == 2 and result[2] == 1, tostring(result[1]) .. tostring(result[2]))
        assert(result.x == 350 and result.y == 40)
        assert(result.dx == 1 and result.dy == -2)
        assert(result.data == "hé")
        assert(result.keys == "B/KeyB/false/true;B/KeyB/true/true;", result.keys)
    )");
}

TEST_F(ScriptLuaTest, InputAndChange){
    EXPECT_LUA(R"(
        result = {input = 0, change = 0, box = 0}
        local text = doc:getElementById("text")
        text:addEventListener("input", function(e) assert(e.type == "input"); result.input = result.input + 1 end)
        text:addEventListener("change", function(e) assert(e.type == "change"); result.change = result.change + 1 end)
        doc:getElementById("check"):addEventListener("change", function() result.box = result.box + 1 end)
        text:focus()
    )");
    context()->ProcessTextInput("xy");
    EXPECT_LUA(R"(
        assert(result.input > 0 and result.change == 0)
        doc:getElementById("text"):blur()
        assert(result.change == 1)
        doc:getElementById("check"):click()
        assert(result.box == 1)
    )");
}

TEST_F(ScriptLuaTest, DeadHandlesRaise){
    EXPECT_LUA(R"(
        el = doc:getElementById("btn")
        result = el.style
        model = el.classList
    )");
    ASSERT_TRUE(document->load("ecs/basic.rml"));
    setDocumentGlobal();

    // the message, after the location of the Lua line
    #define EXPECT_DEAD(code) { const std::string error = code; EXPECT_TRUE(endsWith(error, kHtmlUIDeadElementMessage)) << error; }
    EXPECT_LUA("assert(el:isValid() == false)");
    EXPECT_DEAD(lua("return el.id"));
    EXPECT_DEAD(lua("el.id = 'x'"));
    EXPECT_DEAD(lua("el:getAttribute('id')"));
    EXPECT_DEAD(lua("el:appendChild(doc:getElementById('box'))"));
    EXPECT_DEAD(lua("return result.width"));
    EXPECT_DEAD(lua("result.width = '1px'"));
    EXPECT_DEAD(lua("model:add('x')"));
    // equality and tostring still work
    EXPECT_LUA("assert(el == el and tostring(el) == 'UIElement(invalid)')");
}

TEST_F(ScriptLuaTest, DetachedPoolAndGarbageCollection){
    EXPECT_LUA(R"(
        local made = doc:createElement("div")
        made.id = "temp"
    )");
    EXPECT_EQ(HtmlUIElementRegistry::poolSize(), 1u);
    update();
    EXPECT_LUA("collectgarbage(); collectgarbage()");
    update();
    EXPECT_EQ(HtmlUIElementRegistry::poolSize(), 0u);

    // a removed child kept in a global survives updates and goes back in
    EXPECT_LUA(R"(el = doc:getElementById("list"):removeChild(doc:getElementById("i2")))");
    update();
    EXPECT_LUA("collectgarbage()");
    update();
    EXPECT_LUA(R"(
        assert(el:isValid() and el.textContent == "two")
        doc:getElementById("outer"):appendChild(el)
        assert(doc:getElementById("i2") == el)
    )");
}

TEST_F(ScriptLuaTest, LoadAndUnloadNotifications){
    EXPECT_LUA(R"(
        result = {loads = 0, unloads = 0}
        doc.onLoad = function() result.loads = result.loads + 1 end
        doc.onUnload = function() result.unloads = result.unloads + 1 end
    )");
    ASSERT_TRUE(document->load("ecs/basic.rml"));
    update();
    EXPECT_LUA("assert(result.loads == 1 and result.unloads == 1, result.loads .. ' ' .. result.unloads)");
    document->reload();
    update();
    EXPECT_LUA("assert(result.loads == 2 and result.unloads == 2)");
}

TEST_F(ScriptLuaTest, ListenersMoveOnReload){
    EXPECT_LUA(R"(
        result = {btn = 0, doc = 0, anon = 0}
        el = doc:getElementById("btn")
        el:addEventListener("click", function() result.btn = result.btn + 1 end)
        doc:addEventListener("click", function() result.doc = result.doc + 1 end)
        local anonymous = doc:getElementById("i1")
        anonymous:addEventListener("click", function() result.anon = result.anon + 1 end)
        anonymous:removeAttribute("id")
        doc:reload()
    )");
    update();
    EXPECT_LUA(R"(
        assert(not el:isValid())
        doc:getElementById("btn"):click()
        assert(result.btn == 1 and result.doc == 1)
        doc:getElementById("i1"):click()
        assert(result.anon == 0 and result.doc == 2)
    )");
}

TEST_F(ScriptLuaTest, LuaRefsReleasedWithTheScene){
    EXPECT_LUA(R"(
        local btn = doc:getElementById("btn")
        btn:addEventListener("click", function() end)
        btn:addEventListener("keydown", function() end, true)
        doc:addEventListener("load", function() end)
        doc:createElement("div"):addEventListener("click", function() end)
    )");
    EXPECT_EQ(HtmlUIScriptState::liveLuaRefs(), 4u);
    // TearDown destroys the scene and checks liveLuaRefs() == 0
}

TEST_F(ScriptLuaTest, LuaFunctionBaseReleasesItsReference){
    // A public lifecycle callback keeps captured Lua values alive only while subscribed.
    // A weak table observes collection without depending on registry slots or subscriber tags.
    EXPECT_LUA(R"(
        local captured = {}
        result = setmetatable({captured}, {__mode = "v"})
        doc.onLoad = function() return captured end
        collectgarbage()
        assert(result[1] ~= nil)
    )");
    document->removeComponent<UIDocumentComponent>();
    update();
    EXPECT_LUA(R"(
        collectgarbage()
        collectgarbage()
        assert(result[1] == nil)
    )");
}

TEST_F(ScriptLua, PrewarmMakesFirstShowColdFree){
    // S93 R15 (AC19): doc:prewarm() makes the glyphs of the hidden pause panel (display: none: "PAUSED" with an outline and
    // a glow, its line and the data-warm digits) on background jobs, placed within HtmlUI.prewarmBudgetMs a frame, and
    // decodes its image; the frames that show the panel then rasterize nothing, draw no effect the slow way and decode
    // nothing
    ASSERT_TRUE(fixture->waitUntilLoaded());
    // the engine's way: distance glyphs on the background lane (this binary makes them at once for its goldens)
    struct AsyncDistanceGlyphs {
        AsyncDistanceGlyphs(){ RmlFontEngine::setSynchronousDistanceGlyphsForTesting(false); }
        ~AsyncDistanceGlyphs(){ RmlFontEngine::setSynchronousDistanceGlyphsForTesting(true); }
    } async;
    EXPECT_LUA(R"(
        assert(HtmlUI.prewarmBudgetMs == 2)
        done = false
        job = doc:prewarm()
        assert(job.progress >= 0 and job.progress <= 1)
        job.onDone = function() done = true end
    )");
    const double slack = test::compat::benchmarkPerfSlack();
    double worst = 0.0;
    int frames = 0;
    for (; frames < 600 && luaString("done") != "true"; frames++){
        GpuEnvironment::drawFrames(1);
        worst = std::max(worst, HtmlUIPrewarm::getLastUpdateMs());
    }
    ASSERT_EQ(luaString("done"), "true") << "the prewarm did not end in " << frames << " frames";
    EXPECT_EQ(luaString("job.done"), "true");
    EXPECT_EQ(luaString("job.progress"), "1.0");
    // the 2 ms placement budget plus 1 ms (enforced by the benchmark run, JASPER_HTMLUI_PERF_SLACK, elsewhere printed)
    std::printf("[bench] ScriptLua.PrewarmMakesFirstShowColdFree: %d frames, the longest placement %.3f ms (budget 3 ms%s)\n", frames, worst,
                slack > 0.0 ? "" : ", not enforced: JASPER_HTMLUI_PERF_SLACK unset");
    if (slack > 0.0){
        EXPECT_LE(worst, 3.0 * slack);
    }

    EXPECT_LUA(R"(
        doc:getElementById("pause").style.display = "block"
        doc:getElementById("pause"):querySelector("p").textContent = "12:34 0987"
    )");
    // the panel's first frames: nothing rasterized, no effect drawn the slow way
    uint32_t decoded = 0;
    auto drawn = [this, &decoded](uint32_t& glyphs, uint32_t& fallbacks){
        glyphs = fallbacks = decoded = 0;
        for (int frame = 0; frame < 3; frame++){
            GpuEnvironment::drawFrames(1);
            glyphs += document->getRenderStats().glyphsRasterized;
            fallbacks += document->getRenderStats().textEffectFallbacks;
            decoded += document->getRenderStats().imagesDecoded;
        }
    };
    uint32_t glyphs = 0, fallbacks = 0;
    drawn(glyphs, fallbacks);
    EXPECT_EQ(glyphs, 0u);
    EXPECT_EQ(fallbacks, 0u);
    EXPECT_EQ(decoded, 0u);
    EXPECT_GT(document->getElementById("pause-icon").getBoundingClientRect().width, 0.0f);
    EXPECT_GT(document->getElementById("pause").getBoundingClientRect().height, 0.0f);
    // the control: characters no prewarm asked for are rasterized when they show
    EXPECT_LUA(R"(doc:getElementById("pause"):querySelector("p").textContent = "QWXZ jkv")");
    drawn(glyphs, fallbacks);
    EXPECT_GT(glyphs, 0u);

    // a done prewarm calls a later onDone at the next update; bad options raise
    EXPECT_LUA(R"(
        late = false
        job.onDone = function() late = true end
    )");
    update();
    EXPECT_EQ(luaString("late"), "true");
    EXPECT_NE(lua("HtmlUI.prewarmText{ text = 'x', effect = 'nonsense(' }"), "");
    EXPECT_NE(lua("HtmlUI.prewarmText('x')"), "");
    EXPECT_LUA(R"lua(
        local text = HtmlUI.prewarmText{ family = "ShellSans", size = 96, weight = "bold", effect = "outline(5px #000)", text = "LEVEL 7" }
        assert(text.progress >= 0)
        job = nil; text = nil; done = nil; late = nil
    )lua");
}
