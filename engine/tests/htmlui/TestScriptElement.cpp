// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// UIElement / UIDocument C++ DOM API (phase 1 §3.9.1): tree navigation, queries, mutation and
// the detached pool, attributes, classes, style, dataset, form controls, scroll and geometry,
// handle lifetimes.

#include "TestScriptCommon.h"

#include "HtmlUIClock.h"
#include "RmlRenderer.h"
#include "htmlui/HtmlUIInspector.h"
#include "subsystem/UIDocumentSystem.h"
#include "object/Camera.h"
#include "object/ui/UIElementInternal.h"
#include "texture/Framebuffer.h"

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ID.h>
#include <RmlUi/Core/Property.h>
#include <RmlUi/Core/Transform.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    class ScriptElementTest : public ScriptTest {};

    // an .html document in a directory of its own, which a test edits (the live patch)
    class ScriptElementHtmlTest : public ScriptTest {
    protected:
        std::filesystem::path dir;
        std::string file;

        const char* documentFile() const override{ return file.c_str(); }

        void SetUp() override{
            const ::testing::TestInfo* info = ::testing::UnitTest::GetInstance()->current_test_info();
            dir = std::filesystem::path(JASPER_HTMLUI_TEST_BINARY_DIR) / "script-element" / info->name();
            std::filesystem::remove_all(dir);
            std::filesystem::create_directories(dir);
            write("page.html", page("Go"));
            file = path("page.html");
            ScriptTest::SetUp();
        }

        static std::string page(const std::string& label){
            return "<!DOCTYPE html>\n<html>\n<head>\n<style>\nbody { margin: 0; }\n"
                   ".btn { display: inline-block; font-size: 20px; padding-left: 4px; }\n</style>\n</head>\n<body>\n"
                   "<div id=\"b\" class=\"btn\">" + label + "</div>\n</body>\n</html>\n";
        }

        std::string path(const std::string& name) const{
            return (dir / name).generic_string();
        }

        // a later write time, so the reload sees an edit
        void write(const std::string& name, const std::string& content){
            const std::filesystem::path target = dir / name;
            std::error_code error;
            const bool existed = std::filesystem::exists(target, error);
            const std::filesystem::file_time_type before = existed ? std::filesystem::last_write_time(target, error) : std::filesystem::file_time_type();
            {
                std::ofstream out(target, std::ios::binary | std::ios::trunc);
                out << content;
            }
            if (existed)
                std::filesystem::last_write_time(target, before + std::chrono::seconds(2), error);
        }

        std::string sourceOf(const std::string& property){
            htmlui::InspectDetail detail;
            std::string error;
            if (!htmlui::HtmlUIInspector::detail(&scene(), document->getEntity(), "#b", {property}, detail, error))
                return error;
            for (const htmlui::InspectStyle& style : detail.styles){
                if (style.property == property)
                    return style.source;
            }
            return std::string();
        }
    };

    // A HUD's elements; a frame of the document is kept when nothing it records changed (S92 R1)
    class ScriptElementSameValueTest : public ScriptElementHtmlTest {
    protected:
        void SetUp() override{
            ScriptElementHtmlTest::SetUp();
            if (HasFatalFailure())
                return;
            document->getBody().setInnerHTML(
                "<div id=\"b\" class=\"btn\">Go</div>"
                "<div id=\"hud\" class=\"shown\"><p id=\"label\">12</p>"
                "<div id=\"bar\" style=\"width: 40px; height: 4px; background-color: #ffffff;\"></div>"
                "<div id=\"knob\" style=\"width: 8px; height: 8px; background-color: #ff0000; transform: translateX(10px);\"></div></div>");
            EXPECT_LUA("doc:addStyleSheet('.hide { display: none; }', 'same-value')");
            update();
        }

        uint32_t drawnFrameKept(){
            GpuEnvironment::drawFrames(1);
            return document->getRenderStats().framesKept;
        }

        // frames until one is kept (nothing changed since the last drawn one)
        bool settle(){
            for (int i = 0; i < 60; i++){
                if (drawnFrameKept() == 1)
                    return true;
            }
            return false;
        }

        // the same-value calls of a HUD, frame after frame: every frame stays the kept one
        void expectKeptWhile(const char* what, const std::function<void()>& calls){
            ASSERT_TRUE(settle()) << what << ": the document never settled";
            for (int frame = 0; frame < 5; frame++){
                calls();
                EXPECT_EQ(drawnFrameKept(), 1u) << what << ", frame " << frame;
            }
        }

        // the element's inline transform: a set that was skipped leaves the same one
        const Rml::Transform* inlineTransform(const UIElement& element){
            Rml::Element* rml = UIElementAccess::get(element);
            if (!rml)
                return nullptr;
            const auto found = rml->GetLocalStyleProperties().find(Rml::PropertyId::Transform);
            if (found == rml->GetLocalStyleProperties().end() || found->second.value.GetType() != Rml::Variant::TRANSFORMPTR)
                return nullptr;
            return found->second.value.Get<Rml::TransformPtr>().get();
        }
    };

    // the first number after "(" of a computed transform ("translateX(75px)": 75)
    float firstTransformNumber(const std::string& transform){
        const size_t open = transform.find('(');
        return open == std::string::npos ? -1.0f : std::strtof(transform.c_str() + open + 1, nullptr);
    }

    std::vector<std::string> ids(const std::vector<UIElement>& elements){
        std::vector<std::string> result;
        for (const UIElement& element : elements){
            result.push_back(element.getId());
        }
        return result;
    }

}

TEST_F(ScriptElementTest, TreeNavigation){
    UIElement list = document->getElementById("list");
    ASSERT_TRUE(list.isValid());
    EXPECT_EQ(list.getTagName(), "div");
    EXPECT_EQ(list.getChildElementCount(), 3);
    EXPECT_EQ(ids(list.getChildren()), (std::vector<std::string>{"i1", "i2", "i3"}));
    EXPECT_EQ(list.getFirstElementChild().getId(), "i1");
    EXPECT_EQ(list.getLastElementChild().getId(), "i3");
    UIElement i2 = document->getElementById("i2");
    EXPECT_EQ(i2.getPreviousElementSibling().getId(), "i1");
    EXPECT_EQ(i2.getNextElementSibling().getId(), "i3");
    EXPECT_FALSE(document->getElementById("i3").getNextElementSibling().isValid());
    EXPECT_TRUE(i2.getParentElement() == list);
    EXPECT_EQ(list.getParentElement().getId(), "outer");

    // the document element is the top: no parent, no siblings
    UIElement body = document->getBody();
    ASSERT_TRUE(body.isValid());
    EXPECT_FALSE(body.getParentElement().isValid());
    EXPECT_FALSE(body.getNextElementSibling().isValid());

    // text nodes are not element children
    UIElement btn = document->getElementById("btn");
    EXPECT_EQ(btn.getChildElementCount(), 1);
    EXPECT_EQ(document->getElementById("i1").getChildElementCount(), 0);
    EXPECT_EQ(document->getElementById("i1").getTextContent(), "one");

    EXPECT_TRUE(list.contains(i2));
    EXPECT_TRUE(list.contains(list));
    EXPECT_FALSE(i2.contains(list));
    EXPECT_FALSE(list.contains(UIElement()));
}

TEST_F(ScriptElementTest, Queries){
    EXPECT_EQ(document->querySelector(".item").getId(), "i1");
    EXPECT_EQ(ids(document->querySelectorAll(".item")), (std::vector<std::string>{"i1", "i2", "i3"}));
    EXPECT_FALSE(document->querySelector(".missing").isValid());
    EXPECT_TRUE(document->querySelectorAll(".missing").empty());

    UIElement outer = document->getElementById("outer");
    EXPECT_EQ(outer.querySelector("#i3").getId(), "i3");
    EXPECT_EQ(outer.querySelectorAll("div").size(), 4u);

    UIElement i3 = document->getElementById("i3");
    EXPECT_TRUE(i3.matches(".item"));
    EXPECT_FALSE(i3.matches("#i1"));
    // closest starts at the element itself, as in the DOM
    EXPECT_TRUE(i3.closest(".item") == i3);
    EXPECT_EQ(i3.closest("#outer").getId(), "outer");
    EXPECT_FALSE(i3.closest("#btn").isValid());
}

TEST_F(ScriptElementTest, IdentityAndClasses){
    UIElement outer = document->getElementById("outer");
    EXPECT_EQ(outer.getClassName(), "a b");
    outer.setClassName("x y");
    EXPECT_TRUE(outer.containsClass("x"));
    EXPECT_FALSE(outer.containsClass("a"));

    outer.addClass("z");
    EXPECT_TRUE(outer.hasClass("z"));
    outer.removeClass("z");
    EXPECT_FALSE(outer.hasClass("z"));
    EXPECT_TRUE(outer.toggleClass("t"));
    EXPECT_TRUE(outer.containsClass("t"));
    EXPECT_FALSE(outer.toggleClass("t"));
    EXPECT_FALSE(outer.containsClass("t"));
    EXPECT_TRUE(outer.toggleClass("f", true));
    EXPECT_TRUE(outer.toggleClass("f", true));
    EXPECT_FALSE(outer.toggleClass("f", false));
    EXPECT_FALSE(outer.containsClass("f"));
    outer.setClass("direct", true);
    EXPECT_TRUE(outer.hasClass("direct"));
    outer.setClass("direct", false);
    EXPECT_FALSE(outer.hasClass("direct"));

    outer.setId("renamed");
    EXPECT_EQ(outer.getId(), "renamed");
    EXPECT_TRUE(document->getElementById("renamed") == outer);
}

TEST_F(ScriptElementTest, AttributesAndDataset){
    UIElement outer = document->getElementById("outer");
    std::map<std::string, std::string> attributes = outer.getAttributes();
    EXPECT_EQ(attributes["id"], "outer");
    EXPECT_EQ(attributes["title"], "T");
    EXPECT_EQ(attributes["data-user-name"], "ann");
    outer.setAttribute("title", "changed");
    EXPECT_EQ(outer.getAttribute("title"), "changed");
    outer.removeAttribute("title");
    EXPECT_FALSE(outer.hasAttribute("title"));
    outer.setAttribute("id", "renamed");
    EXPECT_TRUE(document->getElementById("renamed") == outer);

    EXPECT_EQ(outer.getDataset("userName"), "ann");
    outer.setDataset("gameScore", "12");
    EXPECT_EQ(outer.getAttribute("data-game-score"), "12");
    EXPECT_EQ(outer.getDataset("missing"), "");
}

TEST_F(ScriptElementTest, Style){
    UIElement btn = document->getElementById("btn");
    EXPECT_EQ(btn.getStyle("width"), "100px");
    btn.setStyle("width", "150px");
    update();
    EXPECT_EQ(btn.getStyle("width"), "150px");
    EXPECT_FLOAT_EQ(btn.getOffsetWidth(), 150.0f);
    // "" removes the inline declaration: the stylesheet's value again
    btn.setStyle("width", "");
    update();
    EXPECT_EQ(btn.getStyle("width"), "100px");
    btn.setStyle("height", "10px");
    btn.removeStyle("height");
    update();
    EXPECT_FLOAT_EQ(btn.getOffsetHeight(), 40.0f);
    EXPECT_EQ(btn.getStyle("no-such-property"), "");
}

TEST_F(ScriptElementTest, ContentAndMarkup){
    UIElement label = document->getElementById("label");
    label.setInnerHTML("Hello <span id=\"child\">World</span>");
    UIElement child = document->getElementById("child");
    ASSERT_TRUE(child.isValid());
    EXPECT_EQ(label.getTextContent(), "Hello World");
    label.setTextContent("<b>x</b> &amp;");
    EXPECT_EQ(label.getTextContent(), "<b>x</b> &amp;");
    EXPECT_FALSE(child.isValid());
    label.setTextContent("");
    EXPECT_TRUE(label.getInnerHTML().empty());

    UIElement list = document->getElementById("list");
    list.setInnerHTML("<div id=\"n1\" class=\"item\">new &amp; more</div>");
    EXPECT_EQ(list.getChildElementCount(), 1);
    EXPECT_EQ(document->getElementById("n1").getTextContent(), "new & more");
    EXPECT_NE(list.getInnerHTML().find("n1"), std::string::npos);
}

TEST_F(ScriptElementTest, FormControls){
    UIElement text = document->getElementById("text");
    EXPECT_EQ(text.getValue(), "hello");
    text.setValue("world");
    EXPECT_EQ(text.getValue(), "world");

    UIElement check = document->getElementById("check");
    EXPECT_FALSE(check.getChecked());
    check.setChecked(true);
    EXPECT_TRUE(check.getChecked());
    check.setChecked(false);
    EXPECT_FALSE(check.getChecked());

    EXPECT_FALSE(text.getDisabled());
    text.setDisabled(true);
    EXPECT_TRUE(text.getDisabled());
    EXPECT_TRUE(text.hasAttribute("disabled"));
    text.setDisabled(false);
    EXPECT_FALSE(text.getDisabled());
}

TEST_F(ScriptElementTest, FocusAndClick){
    UIElement text = document->getElementById("text");
    text.focus();
    update();
    EXPECT_TRUE(text.isPseudoClassSet("focus"));
    text.blur();
    update();
    EXPECT_FALSE(text.isPseudoClassSet("focus"));

    int clicks = 0;
    UIElement btn = document->getElementById("btn");
    btn.addEventListener("click", [&](UIEvent& event){
        clicks++;
        EXPECT_EQ(event.getType(), "click");
        EXPECT_TRUE(event.getTarget() == btn);
    });
    btn.click();
    EXPECT_EQ(clicks, 1);
}

TEST_F(ScriptElementTest, ScrollAndGeometry){
    UIElement scroller = document->getElementById("scroller");
    EXPECT_FLOAT_EQ(scroller.getClientHeight(), 50.0f);
    EXPECT_GE(scroller.getScrollHeight(), 400.0f);
    scroller.setScrollTop(120);
    EXPECT_FLOAT_EQ(scroller.getScrollTop(), 120.0f);
    scroller.scrollBy(0, 30);
    EXPECT_FLOAT_EQ(scroller.getScrollTop(), 150.0f);
    scroller.scrollTo(0, 10);
    EXPECT_FLOAT_EQ(scroller.getScrollTop(), 10.0f);
    scroller.setScrollLeft(0);
    EXPECT_FLOAT_EQ(scroller.getScrollLeft(), 0.0f);
    EXPECT_GT(scroller.getScrollWidth(), 0.0f);
    EXPECT_GT(scroller.getClientWidth(), 0.0f);

    UIElement btn = document->getElementById("btn");
    EXPECT_FLOAT_EQ(btn.getOffsetLeft(), 300.0f);
    EXPECT_FLOAT_EQ(btn.getOffsetTop(), 20.0f);
    EXPECT_FLOAT_EQ(btn.getOffsetWidth(), 100.0f);
    EXPECT_FLOAT_EQ(btn.getOffsetHeight(), 40.0f);
    UIRect rect = btn.getBoundingClientRect();
    EXPECT_FLOAT_EQ(rect.x, 300.0f);
    EXPECT_FLOAT_EQ(rect.y, 20.0f);
    EXPECT_FLOAT_EQ(rect.width, 100.0f);
    EXPECT_FLOAT_EQ(rect.height, 40.0f);
    EXPECT_FLOAT_EQ(rect.right, 400.0f);
    EXPECT_FLOAT_EQ(rect.bottom, 60.0f);

    // transforms (as of the last drawn frame, like RmlUi's hit test) move the client rect
    ASSERT_TRUE(fixture->waitUntilLoaded());
    UIRect moved = document->getElementById("moved").getBoundingClientRect();
    EXPECT_NEAR(moved.left, 40.0f, 0.01f);
    EXPECT_NEAR(moved.right, 90.0f, 0.01f);
    EXPECT_NEAR(moved.top, 300.0f, 0.01f);

    // scrollIntoView scrolls the container to the child
    scroller.setScrollTop(0);
    UIElement tall = document->getElementById("tall");
    tall.setInnerHTML("<div style=\"height: 10px; margin-top: 300px;\" id=\"deep\"></div>");
    update();
    document->getElementById("deep").scrollIntoView(true);
    EXPECT_GT(scroller.getScrollTop(), 200.0f);
}

TEST_F(ScriptElementTest, MutationAndDetachedPool){
    UIElement list = document->getElementById("list");
    UIElement created = document->createElement("div");
    ASSERT_TRUE(created.isValid());
    EXPECT_FALSE(created.getParentElement().isValid());
    created.setId("c1");
    created.addClass("item");
    created.setTextContent("four");

    EXPECT_TRUE(list.appendChild(created) == created);
    EXPECT_EQ(ids(list.getChildren()), (std::vector<std::string>{"i1", "i2", "i3", "c1"}));
    EXPECT_TRUE(document->getElementById("c1") == created);

    // insertBefore moves an element that is already in the tree
    list.insertBefore(created, document->getElementById("i1"));
    EXPECT_EQ(ids(list.getChildren()), (std::vector<std::string>{"c1", "i1", "i2", "i3"}));
    // a null reference appends
    list.insertBefore(created, UIElement());
    EXPECT_EQ(ids(list.getChildren()), (std::vector<std::string>{"i1", "i2", "i3", "c1"}));

    // removed children stay usable and can be inserted again
    UIElement i2 = document->getElementById("i2");
    UIElement removed = list.removeChild(i2);
    EXPECT_TRUE(removed == i2);
    EXPECT_TRUE(i2.isValid());
    EXPECT_EQ(i2.getTextContent(), "two");
    EXPECT_FALSE(document->getElementById("i2").isValid());
    update();
    EXPECT_TRUE(i2.isValid()) << "a detached element with a handle survives the update";
    list.appendChild(i2);
    EXPECT_EQ(ids(list.getChildren()), (std::vector<std::string>{"i1", "i3", "c1", "i2"}));

    // replaceChild returns the old child, detached
    UIElement text = document->createTextNode("plain");
    EXPECT_EQ(text.getTextContent(), "plain");
    UIElement old = list.replaceChild(document->createElement("p"), document->getElementById("i1"));
    EXPECT_EQ(old.getId(), "i1");
    EXPECT_FALSE(old.getParentElement().isValid());
    EXPECT_EQ(list.getFirstElementChild().getTagName(), "p");

    // remove()
    created.remove();
    EXPECT_FALSE(document->getElementById("c1").isValid());
    EXPECT_TRUE(created.isValid());

    // cloneNode: deep copies the children, shallow does not
    UIElement outer = document->getElementById("outer");
    UIElement deep = outer.cloneNode(true);
    UIElement shallow = outer.cloneNode(false);
    EXPECT_EQ(deep.getId(), "outer");
    EXPECT_GT(deep.getChildElementCount(), 0);
    EXPECT_EQ(shallow.getChildElementCount(), 0);
    EXPECT_TRUE(shallow.hasClass("a"));

    // DOM errors: a cycle, a reference that is not a child
    TestSystem::get().clearLogs();
    EXPECT_FALSE(i2.appendChild(list).isValid());
    EXPECT_FALSE(list.insertBefore(document->createElement("b"), outer).isValid());
    EXPECT_FALSE(list.removeChild(outer).isValid());
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_ERROR), 3u);
    TestSystem::get().clearLogs();
}

TEST_F(ScriptElementTest, DescendantKeepsDetachedTreeAlive){
    UIElement child;
    {
        UIElement created = document->createElement("div");
        created.setId("detached");
        child = document->createElement("span");
        child.setTextContent("kept");
        created.appendChild(child);
    }
    update();
    ASSERT_TRUE(child.isValid()) << "a descendant handle keeps its detached tree alive";
    UIElement parent = child.getParentElement();
    ASSERT_TRUE(parent.isValid());
    EXPECT_EQ(parent.getId(), "detached");
    document->getBody().appendChild(parent);
    EXPECT_EQ(document->getElementById("detached").getTextContent(), "kept");
}

TEST_F(ScriptElementTest, DocumentApi){
    EXPECT_EQ(document->getTitle(), "script dom");
    document->setTitle("renamed");
    EXPECT_EQ(document->getTitle(), "renamed");
    EXPECT_TRUE(document->isLoaded());
    EXPECT_EQ(document->getTargetTexture(), nullptr);

    int clicks = 0;
    uint64_t id = document->addEventListener("click", [&](UIEvent&){ clicks++; });
    EXPECT_NE(id, 0u);
    document->getElementById("btn").click();
    EXPECT_EQ(clicks, 1);
    document->removeEventListener(id);
    document->getElementById("btn").click();
    EXPECT_EQ(clicks, 1);

    UIDocument::setDebuggerVisible(false);
    EXPECT_FALSE(UIDocument::isDebuggerVisible());
}

// S16 R28 (AC18): UIDocument:getRenderStats() is the HtmlUIRenderStats of the document's context,
// every field by its name, the same values as the C++ API
TEST_F(ScriptElementTest, RenderStats){
    // the statistics of a replayed frame: S92 R1 keeps an unchanged one (no pass, no draw)
    const bool reuse = RmlRenderer::isFrameReuse();
    RmlRenderer::setFrameReuseForTesting(false);
    struct Restore { bool on; ~Restore(){ RmlRenderer::setFrameReuseForTesting(on); } } restore{reuse};
    GpuEnvironment::drawFrames(3);
    const HtmlUIRenderStats stats = document->getRenderStats();
    EXPECT_GT(stats.drawCalls, 0u);
    EXPECT_GE(stats.geometrySubmitted, stats.drawCalls > 0 ? 1u : 0u);
    EXPECT_LUA("result = doc:getRenderStats()");
    stats.forEachField([this](const char* name, uint32_t value){
        lua_getglobal(L, "result");
        ASSERT_TRUE(lua_istable(L, -1));
        lua_getfield(L, -1, name);
        EXPECT_TRUE(lua_isinteger(L, -1)) << name;
        EXPECT_EQ((uint32_t)lua_tointeger(L, -1), value) << name;
        lua_pop(L, 2);
    });
    EXPECT_EQ(luaString("doc:getRenderStats().drawCalls"), std::to_string(stats.drawCalls));
    EXPECT_EQ(luaString("doc:getRenderStats().atlasBytes"), std::to_string(stats.atlasBytes));
}

// #1078: el:setTexture(framebuffer) shows a camera's target in an <img>, nil gives the src back;
// anything else than a Framebuffer or nil, an element that is not an <img> and a dead element raise
TEST_F(ScriptElementTest, SetTextureTakesAFramebufferOrNil){
    Camera& camera = fixture->add<Camera>();
    camera.setRenderToTexture(true);
    camera.setFramebufferSize(32, 16);
    ASSERT_TRUE(luabridge::push(L, camera.getFramebuffer()));
    lua_setglobal(L, "fb");
    EXPECT_LUA(R"lua(
        el = doc:createElement("img")
        doc:getElementById("outer"):appendChild(el)
        el:setTexture(fb)
    )lua");
    UIElement image = document->getElementById("outer").getLastElementChild();
    ASSERT_EQ(image.getTagName(), "img");
    EXPECT_TRUE(image.hasTexture());
    EXPECT_LUA("el:setTexture(nil)");
    EXPECT_FALSE(image.hasTexture());
    EXPECT_LUA("el:setTexture(fb); el:setTexture()");
    EXPECT_FALSE(image.hasTexture());

    std::string error = lua("el:setTexture('ui/a.png')");
    EXPECT_NE(error.find("must be a Framebuffer (camera:getFramebuffer()) or nil"), std::string::npos) << error;
    error = lua("doc:getElementById('btn'):setTexture(fb)");
    EXPECT_NE(error.find("UIElement.setTexture: <div> is not an <img>"), std::string::npos) << error;
    // a dead element: its document is replaced
    ASSERT_TRUE(document->load("ecs/basic.rml"));
    setDocumentGlobal();
    error = lua("el:setTexture(fb)");
    EXPECT_NE(error.find(kHtmlUIDeadElementMessage), std::string::npos) << error;
    lua("fb = nil");
}

// S93 R28 (AC32): a keyword reads back as the first name registered for its value: 'hidden', not its alias 'collapse'
TEST_F(ScriptElementTest, VisibilityHiddenReadsHidden){
    UIElement btn = document->getElementById("btn");
    btn.setStyle("visibility", "hidden");
    update();
    EXPECT_EQ(btn.getStyle("visibility"), "hidden");
    EXPECT_LUA("local el = doc:getElementById('btn'); el.style.visibility = 'collapse'; result = el.style.visibility");
    EXPECT_EQ(luaString("result"), "hidden");
    EXPECT_LUA("local el = doc:getElementById('btn'); el.style.visibility = 'visible'; result = el.style.visibility");
    EXPECT_EQ(luaString("result"), "visible");
}

// S93 R29 (AC33): a sheet a script adds goes through the compat layer and cascades after the document's own (a
// pseudo-element included); disabling and removing it restores the old style; it survives a live patch and a
// rebuild; inspect_ui names its source; its problems are the document's diagnostics
TEST_F(ScriptElementHtmlTest, AddStyleSheetTargetsPseudoElements){
    UIElement button = document->getElementById("b");
    ASSERT_TRUE(button.isValid());
    EXPECT_EQ(button.getStyle("padding-left"), "4px");
    const float plain = button.getOffsetWidth();

    EXPECT_LUA("sheet = doc:addStyleSheet(\".btn::before { content: '>>>'; }\\n.btn { padding-left: 30px; }\", 'press-tint')");
    update();
    EXPECT_EQ(button.getStyle("padding-left"), "30px");
    // the padding and the ::before text
    EXPECT_GT(button.getOffsetWidth(), plain + 26.0f + 5.0f);
    EXPECT_EQ(luaString("sheet.name"), "press-tint");
    EXPECT_EQ(luaString("sheet.enabled"), "true");
    const std::string source = sourceOf("padding-left");
    EXPECT_EQ(source.rfind("injected:press-tint:2", 0), 0u) << source;

    EXPECT_LUA("sheet.enabled = false");
    update();
    EXPECT_EQ(button.getStyle("padding-left"), "4px");
    EXPECT_NEAR(button.getOffsetWidth(), plain, 0.5f);
    EXPECT_LUA("sheet.enabled = true");
    update();
    EXPECT_EQ(button.getStyle("padding-left"), "30px");

    // a file
    write("extra.css", ".btn { padding-right: 12px; }\n");
    EXPECT_LUA("extra = doc:addStyleSheetFile('" + path("extra.css") + "')");
    update();
    EXPECT_EQ(button.getStyle("padding-right"), "12px");
    EXPECT_EQ(sourceOf("padding-right").rfind(path("extra.css") + ":1", 0), 0u) << sourceOf("padding-right");

    // the live patch keeps the elements and the sheets
    write("page.html", page("Go!"));
    UIDocumentSystem& system = *scene().getSystem<UIDocumentSystem>();
    system.reloadChangedFiles({file});
    update();
    update();
    EXPECT_EQ(system.getLastReloadReport(document->getEntity()).mode, "patch") << system.getLastReloadReport(document->getEntity()).fallbackReason;
    EXPECT_TRUE(button == document->getElementById("b"));
    EXPECT_EQ(button.getStyle("padding-left"), "30px");
    EXPECT_EQ(button.getStyle("padding-right"), "12px");
    // a rebuild too
    document->reload(UIReloadMode::REBUILD);
    update();
    button = document->getElementById("b");
    ASSERT_TRUE(button.isValid());
    EXPECT_EQ(button.getStyle("padding-left"), "30px");

    // the sheet's problems are the document's, at the sheet's lines
    EXPECT_LUA("bad = doc:addStyleSheet('.btn {\\n  frobnicate: 1;\\n}', 'bad')");
    update();
    bool reported = false;
    for (const htmlui::compat::Diagnostic& diagnostic : document->getDiagnostics())
        reported |= (diagnostic.file == "injected:bad" && diagnostic.line == 2);
    EXPECT_TRUE(reported);

    EXPECT_LUA("sheet:remove(); extra:remove(); bad:remove()");
    update();
    EXPECT_EQ(button.getStyle("padding-left"), "4px");
    EXPECT_EQ(luaString("sheet.valid"), "false");
    EXPECT_LUA("sheet.enabled = true");   // a removed sheet: a no-op
    update();
    EXPECT_EQ(button.getStyle("padding-left"), "4px");
    lua("sheet, extra, bad = nil, nil, nil");
}

// #255: "" or a CSS-wide keyword on translate / rotate / scale concerns that property alone (the fork has them,
// FORK.md P3-A4). They were written as 'transform', so a script that wrote transform and then rotate = "" lost its scale.
TEST_F(ScriptElementHtmlTest, EmptyIndividualTransformKeepsTheInlineTransform){
    UIElement button = document->getElementById("b");
    ASSERT_TRUE(button.isValid());
    EXPECT_LUA("local el = doc:getElementById('b'); el.style.transform = 'scale(2)'; el.style.translate = '10px 0px'; "
               "el.style.rotate = ''; el.style.translate = ''; el.style.scale = 'initial'; result = el.style.transform");
    const std::string inLua = luaString("result");
    EXPECT_NE(inLua.find("scale(2"), std::string::npos) << inLua;
    update();
    EXPECT_NE(button.getStyle("transform").find("scale(2"), std::string::npos) << button.getStyle("transform");
}

// #275: a geometry read lays the document out first when a change since its last update can move a box, as a browser
// does. In the call that un-hid it, an element read 0 (its subtree still computed display: none) until the next frame.
TEST_F(ScriptElementHtmlTest, GeometryReadAfterUnhidingLaysOut){
    UIElement body = document->getBody();
    UIElement button = document->getElementById("b");
    ASSERT_TRUE(body.isValid() && button.isValid());
    const float width = button.getOffsetWidth();
    ASSERT_GT(width, 0.0f);

    body.setStyle("display", "none");
    update();
    EXPECT_FLOAT_EQ(button.getOffsetWidth(), 0.0f);
    body.setStyle("display", "");
    EXPECT_FLOAT_EQ(button.getOffsetWidth(), width) << "read in the call that showed it";
    EXPECT_FLOAT_EQ(button.getBoundingClientRect().width, width);

    // a box that grows, read at once (from Lua too)
    button.setStyle("padding-left", "40px");
    EXPECT_FLOAT_EQ(button.getOffsetWidth(), width + 36.0f);
    EXPECT_LUA("local el = doc:getElementById('b'); el.style.paddingLeft = '4px'; result = el.offsetWidth");
    EXPECT_EQ(std::stof(luaString("result")), width);
}

// #264: addEventListener's {passive = true} makes a passive listener (HtmlUIContext's pass-through skips it)
TEST_F(ScriptElementTest, PassiveListenerOption){
    EXPECT_LUA("doc:getElementById('btn'):addEventListener('click', function() end, {passive = true})");
    EXPECT_LUA("doc:getElementById('btn'):addEventListener('mousedown', function() end, {capture = true})");
    Rml::ElementDocument* rml = scene().getSystem<UIDocumentSystem>()->getDocument(document->getEntity());
    ASSERT_NE(rml, nullptr);
    Rml::Element* btn = rml->GetElementById("btn");
    ASSERT_NE(btn, nullptr);
    int seen = 0;
    for (HtmlUIEventListener* listener : HtmlUIEventListener::listenersOf(btn)){
        if (listener->getDomType() == "click"){
            EXPECT_TRUE(listener->isPassive());
            seen++;
        }else if (listener->getDomType() == "mousedown"){
            EXPECT_FALSE(listener->isPassive());
            seen++;
        }
    }
    EXPECT_EQ(seen, 2);
}

// A HUD that sets every frame what an element already has keeps its frames (a game project's
// performance audit): a class already in that state, a style already the element's inline value, the text already
// its one text node. RmlUi already skipped an unchanged class; the style and the text dirtied the element.
TEST_F(ScriptElementSameValueTest, SameClassKeepsTheFrame){
    UIElement hud = document->getElementById("hud");
    ASSERT_TRUE(hud.isValid());
    expectKeptWhile("class", [&]{
        hud.setClass("shown", true);
        hud.setClass("hide", false);
        EXPECT_LUA("local el = doc:getElementById('hud'); el:setClass('shown', true); el.classList:add('shown'); el.classList:remove('hide')");
    });
    hud.setClass("hide", true);
    EXPECT_EQ(drawnFrameKept(), 0u) << "a class that changes draws again";
}

TEST_F(ScriptElementSameValueTest, SameTextKeepsTheFrame){
    UIElement label = document->getElementById("label");
    ASSERT_TRUE(label.isValid());
    ASSERT_EQ(label.getTextContent(), "12");
    const Rml::Element* node = UIElementAccess::get(label)->GetFirstChild();
    expectKeptWhile("text", [&]{
        label.setTextContent("12");
        EXPECT_LUA("doc:getElementById('label').textContent = '12'");
    });
    EXPECT_EQ(UIElementAccess::get(label)->GetFirstChild(), node) << "the text node was made again";
    label.setTextContent("13");
    EXPECT_EQ(drawnFrameKept(), 0u) << "a text that changes draws again";
    EXPECT_EQ(label.getTextContent(), "13");
    EXPECT_LUA("doc:getElementById('label').textContent = '14'");
    EXPECT_EQ(label.getTextContent(), "14");
}

TEST_F(ScriptElementSameValueTest, SameStyleKeepsTheFrame){
    UIElement bar = document->getElementById("bar");
    ASSERT_TRUE(bar.isValid());
    expectKeptWhile("style", [&]{
        EXPECT_TRUE(bar.setStyleProperty("width", "40px"));
        // the same parsed value, written another way
        EXPECT_TRUE(bar.setStyleProperty("width", "40.0px"));
        EXPECT_LUA("local el = doc:getElementById('bar'); el:setStyleProperty('height', '4px'); el.style.width = '40px'; "
                   "el.style.backgroundColor = '#fff'");
    });
    EXPECT_TRUE(bar.setStyleProperty("width", "41px"));
    EXPECT_EQ(drawnFrameKept(), 0u) << "a style that changes draws again";
    EXPECT_EQ(bar.getStyle("width"), "41px");

    // a value only the stylesheet holds still becomes the inline one
    UIElement button = document->getElementById("b");
    ASSERT_TRUE(button.isValid());
    EXPECT_EQ(button.getCssText().find("padding-left"), std::string::npos) << button.getCssText();
    EXPECT_TRUE(button.setStyleProperty("padding-left", "4px"));
    EXPECT_NE(button.getCssText().find("padding-left"), std::string::npos) << button.getCssText();
}

// A transform is compared by its primitives (RmlUi holds it by pointer): the same one is no change; the
// same matrix written with other primitives is still set
TEST_F(ScriptElementSameValueTest, SameTransformKeepsTheFrame){
    UIElement knob = document->getElementById("knob");
    ASSERT_TRUE(knob.isValid());
    const Rml::Transform* held = inlineTransform(knob);
    ASSERT_NE(held, nullptr);
    expectKeptWhile("transform", [&]{
        EXPECT_TRUE(knob.setStyleProperty("transform", "translateX(10px)"));
        EXPECT_LUA("doc:getElementById('knob').style.transform = 'translateX(10px)'");
    });
    EXPECT_EQ(inlineTransform(knob), held) << "the same transform was set again";
    EXPECT_TRUE(knob.setStyleProperty("transform", "translate(10px, 0px)"));
    EXPECT_NE(inlineTransform(knob), held) << "other primitives of the same matrix were skipped";
    held = inlineTransform(knob);
    EXPECT_TRUE(knob.setStyleProperty("transform", "translateX(11px)"));
    EXPECT_NE(inlineTransform(knob), held);
    EXPECT_EQ(drawnFrameKept(), 0u) << "a transform that changes draws again";
}

// The running transition's target set again is no change: it ends when it was going to, with one start
// and one end. (An identical transform counted as changed, so this set restarted it with a full duration.)
TEST_F(ScriptElementSameValueTest, SameTransformKeepsARunningTransition){
    UIElement knob = document->getElementById("knob");
    ASSERT_TRUE(knob.isValid());
    int starts = 0, ends = 0, cancels = 0;
    knob.addEventListener("transitionstart", [&](UIEvent&){ starts++; });
    knob.addEventListener("transitionend", [&](UIEvent&){ ends++; });
    knob.addEventListener("transitioncancel", [&](UIEvent&){ cancels++; });
    struct Release { ~Release(){ HtmlUIClock::setFixedTime(std::nullopt); } } release;
    const double t0 = 100.0;
    // from translateX(10px) to 0, and that transition over before the one the test watches
    HtmlUIClock::setFixedTime(t0 - 10.0);
    knob.setStyle("transition", "transform 1s linear");
    update();
    EXPECT_TRUE(knob.setStyleProperty("transform", "translateX(0px)"));
    update();
    HtmlUIClock::setFixedTime(t0);
    update();
    update();
    ASSERT_NEAR(firstTransformNumber(knob.getStyle("transform")), 0.0f, 0.01f) << knob.getStyle("transform");
    starts = ends = cancels = 0;

    EXPECT_TRUE(knob.setStyleProperty("transform", "translateX(100px)"));
    update();
    HtmlUIClock::setFixedTime(t0 + 0.5);
    update();
    EXPECT_NEAR(firstTransformNumber(knob.getStyle("transform")), 50.0f, 1.0f) << knob.getStyle("transform");
    EXPECT_TRUE(knob.setStyleProperty("transform", "translateX(100px)"));
    update();
    HtmlUIClock::setFixedTime(t0 + 0.75);
    update();
    EXPECT_NEAR(firstTransformNumber(knob.getStyle("transform")), 75.0f, 1.0f) << "the transition restarted: " << knob.getStyle("transform");
    HtmlUIClock::setFixedTime(t0 + 1.05);
    update();
    update();
    EXPECT_NEAR(firstTransformNumber(knob.getStyle("transform")), 100.0f, 0.01f) << knob.getStyle("transform");
    EXPECT_EQ(starts, 1);
    EXPECT_EQ(ends, 1) << "the transition did not end at its time";
    EXPECT_EQ(cancels, 0);
}
