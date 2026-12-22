// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "UIDocument.h"
#include "HtmlUIEventListener.h"
#include "HtmlUIScriptInternal.h"

#include "Engine.h"
#include "htmlui/effects/EffectRuntime.h"
#include "Log.h"
#include "subsystem/UIDocumentSystem.h"
#include "htmlui/compat/LuaHooks.h"
#include "htmlui/HtmlUIPrewarm.h"

#include <RmlUi/Core/ElementDocument.h>

using namespace jasperengine;

namespace {

    // the loaded RmlUi document, loading it first when it is due (a script's init can run
    // before the system's first update)
    Rml::ElementDocument* loadedDocument(Scene* scene, Entity entity){
        UIDocumentSystem* system = scene->getSystem<UIDocumentSystem>().get();
        Rml::ElementDocument* document = system->getDocument(entity);
        if (!document){
            const UIDocumentComponent* component = scene->findComponent<UIDocumentComponent>(entity);
            if (component && component->needReload && !component->filename.empty() && system->loadDocumentNow(entity)){
                document = system->getDocument(entity);
                system->getScriptState().fireNotifications();
            }
        }
        return document;
    }

}

UIDocument::UIDocument(Scene* scene): GameObject(scene){
    addComponent<UIDocumentComponent>();
}

UIDocument::UIDocument(Scene* scene, Entity entity): GameObject(scene, entity){
}

UIDocument::~UIDocument(){
}

UIDocument::UIDocument(const UIDocument& rhs) = default;
UIDocument& UIDocument::operator=(const UIDocument& rhs) = default;
UIDocument::UIDocument(UIDocument&& rhs) noexcept = default;
UIDocument& UIDocument::operator=(UIDocument&& rhs) noexcept = default;

void UIDocument::setFilename(const std::string& filename){
    UIDocumentComponent& document = getComponent<UIDocumentComponent>();

    // the same file again only retries a load that failed (reload() reloads a loaded one)
    if (document.filename != filename || document.loadFailed){
        document.filename = filename;
        document.needReload = true;
    }
}

const std::string& UIDocument::getFilename() const{
    return getComponent<UIDocumentComponent>().filename;
}

bool UIDocument::load(const std::string& filename){
    UIDocumentComponent& document = getComponent<UIDocumentComponent>();
    document.filename = filename;
    document.needReload = true;

    UIDocumentSystem* system = scene->getSystem<UIDocumentSystem>().get();
    const bool loaded = system->loadDocumentNow(entity);
    // onUnload/onLoad of this load run now, as the load event of a browser
    system->getScriptState().fireNotifications();
    return loaded;
}

void UIDocument::reload(){
    // keeps scroll, focus, form values and id-ed listeners (§3.8.6); without a view the next
    // update after systemViewLoaded loads it
    scene->getSystem<UIDocumentSystem>()->reloadDocument(entity, true);
}

void UIDocument::reload(UIReloadMode mode){
    scene->getSystem<UIDocumentSystem>()->reloadDocument(entity, true, mode);
}

void UIDocument::setOnReload(std::function<void(const UIReloadReport&)> callback){
    getComponent<UIDocumentComponent>().onReload = std::move(callback);
    getComponent<UIDocumentComponent>().onReloadLua.reset();
}

UIReloadReport UIDocument::getLastReloadReport() const{
    return scene->getSystem<UIDocumentSystem>()->getLastReloadReport(entity);
}

bool UIDocument::isLoaded() const{
    return getComponent<UIDocumentComponent>().loaded;
}

void UIDocument::show(){
    setVisible(true);
}

void UIDocument::hide(){
    setVisible(false);
}

void UIDocument::setVisible(bool visible){
    getComponent<UIDocumentComponent>().enabled = visible;
}

bool UIDocument::isVisible() const{
    return getComponent<UIDocumentComponent>().enabled;
}

void UIDocument::setSortOrder(int sortOrder){
    getComponent<UIDocumentComponent>().sortOrder = sortOrder;
}

int UIDocument::getSortOrder() const{
    return getComponent<UIDocumentComponent>().sortOrder;
}

void UIDocument::setUpdateMode(UIDocumentUpdateMode mode){
    UIDocumentComponent& component = getComponent<UIDocumentComponent>();
    component.updateMode = mode;
    // a loaded document takes it now (the system's next update would too): an animation a
    // script starts next runs on it
    if (Rml::ElementDocument* document = scene->getSystem<UIDocumentSystem>()->getDocument(entity)){
        document->SetAnimationClock(HtmlUIClock::animationClockOf(mode));
        component.appliedUpdateMode = mode;
    }
}

UIDocumentUpdateMode UIDocument::getUpdateMode() const{
    return getComponent<UIDocumentComponent>().updateMode;
}

void UIDocument::setMenu(bool menu){
    getComponent<UIDocumentComponent>().isMenu = menu;
}

bool UIDocument::isMenu() const{
    return getComponent<UIDocumentComponent>().isMenu;
}

void UIDocument::setGamepadCursor(bool enabled){
    getComponent<UIDocumentComponent>().gamepadCursor = enabled;
}

bool UIDocument::isGamepadCursor() const{
    return getComponent<UIDocumentComponent>().gamepadCursor;
}

UIElement UIDocument::getElementById(const std::string& id) const{
    loadedDocument(scene, entity);
    UIElement element = scene->getSystem<UIDocumentSystem>()->getElementById(entity, id);
    // the rows of a data-for come before their template; a template without rows is no element
    if (UIElementAccess::isDataForTemplate(UIElementAccess::get(element)))
        return UIElement();
    return element;
}

UIElement UIDocument::getBody() const{
    // an HTML document's <body> (RML htmlbody); RmlUi's document element otherwise
    if (Rml::Element* body = htmlui::compat::LuaHooks::body(loadedDocument(scene, entity)))
        return UIElementAccess::wrap(body);
    return scene->getSystem<UIDocumentSystem>()->getDocumentBody(entity);
}

// ---- phase 1 ----

UIElement UIDocument::querySelector(const std::string& selector) const{
    Rml::ElementDocument* document = loadedDocument(scene, entity);
    if (!document)
        return UIElement();
    // HTML documents: CSS names (body, template, :focus, ...) -> RML (p2-html, hook H5)
    const bool compat = htmlui::compat::LuaHooks::isCompat(document);
    const std::string rewritten = compat ? htmlui::compat::LuaHooks::selector(selector) : selector;
    Rml::Element* found = document->QuerySelector(rewritten);
    // past a data-for template: the first match that is not one
    if (UIElementAccess::isDataForTemplate(found)){
        Rml::ElementList elements;
        document->QuerySelectorAll(elements, rewritten);
        found = nullptr;
        for (Rml::Element* candidate : elements){
            if (!UIElementAccess::isDataForTemplate(candidate)){
                found = candidate;
                break;
            }
        }
    }
    return UIElementAccess::wrap(found);
}

std::vector<UIElement> UIDocument::querySelectorAll(const std::string& selector) const{
    std::vector<UIElement> result;
    Rml::ElementDocument* document = loadedDocument(scene, entity);
    if (!document)
        return result;
    Rml::ElementList elements;
    const bool compat = htmlui::compat::LuaHooks::isCompat(document);
    document->QuerySelectorAll(elements, compat ? htmlui::compat::LuaHooks::selector(selector) : selector);
    result.reserve(elements.size());
    for (Rml::Element* element : elements){
        if (!UIElementAccess::isDataForTemplate(element))
            result.push_back(UIElementAccess::wrap(element));
    }
    return result;
}

UIElement UIDocument::createElement(const std::string& tag) const{
    Rml::ElementDocument* document = loadedDocument(scene, entity);
    if (!document){
        Log::error("[HTML UI] UIDocument::createElement('%s'): the document is not loaded", tag.c_str());
        return UIElement();
    }
    // detached until it is inserted: the pool keeps it while a handle does
    return UIElementAccess::wrap(HtmlUIElementRegistry::adopt(document->CreateElement(tag), document));
}

UIElement UIDocument::createTextNode(const std::string& text) const{
    Rml::ElementDocument* document = loadedDocument(scene, entity);
    if (!document){
        Log::error("[HTML UI] UIDocument::createTextNode: the document is not loaded");
        return UIElement();
    }
    return UIElementAccess::wrap(HtmlUIElementRegistry::adopt(document->CreateTextNode(text), document));
}

std::string UIDocument::getTitle() const{
    Rml::ElementDocument* document = loadedDocument(scene, entity);
    return document ? document->GetTitle() : std::string();
}

void UIDocument::setTitle(const std::string& title){
    if (Rml::ElementDocument* document = loadedDocument(scene, entity))
        document->SetTitle(title);
}

uint64_t UIDocument::addEventListener(const std::string& type, std::function<void(UIEvent&)> fn, bool capture, bool passive){
    Rml::ElementDocument* document = loadedDocument(scene, entity);
    if (!document){
        Log::error("[HTML UI] UIDocument::addEventListener('%s'): the document is not loaded", type.c_str());
        return 0;
    }
    return UIElementAccess::wrap(document).addEventListener(type, std::move(fn), capture, passive);
}

void UIDocument::removeEventListener(uint64_t listenerId){
    if (Rml::ElementDocument* document = scene->getSystem<UIDocumentSystem>()->getDocument(entity))
        UIElementAccess::wrap(document).removeEventListener(listenerId);
}

UIDataModel UIDocument::createDataModel(const std::string& name, const UIValue& initial){
    UIDocumentSystem* system = scene->getSystem<UIDocumentSystem>().get();
    std::string error;
    HtmlUIDataModelRecord* record = system->getScriptState().createModel(entity, name, initial, error);
    if (!record){
        Log::error("[HTML UI] UIDocument::createDataModel: %s", error.c_str());
        return UIDataModel();
    }
    UIDataModel model = HtmlUIScriptState::makeHandle(record);
    // RmlUi binds data-model while parsing: a loaded document that uses it reloads now
    system->getScriptState().reloadUsersOf(entity, name);
    return model;
}

UIDataModel UIDocument::getDataModel(const std::string& name) const{
    UIDocumentSystem* system = scene->getSystem<UIDocumentSystem>().get();
    HtmlUIDataModelRecord* record = system->getScriptState().findModel(name);
    return (record && record->owner == entity) ? HtmlUIScriptState::makeHandle(record) : UIDataModel();
}

void UIDocument::removeDataModel(const std::string& name){
    UIDocumentSystem* system = scene->getSystem<UIDocumentSystem>().get();
    HtmlUIDataModelRecord* record = system->getScriptState().findModel(name);
    if (record && record->owner == entity)
        system->getScriptState().removeModel(name);
}

void UIDocument::setDebuggerVisible(bool visible){
    if (Scene* main = Engine::getScene())
        main->getSystem<UIDocumentSystem>()->setDebuggerVisible(visible);
}

void UIDocument::setEffectTime(std::optional<double> seconds){
    htmlui::EffectClock::setFixedTime(seconds);
}

size_t UIDocument::getPendingEffectReplays(){
    return htmlui::EffectRuntime::get().pendingReplays();
}

double UIDocument::getEffectTime(){
    return htmlui::EffectClock::now();
}

bool UIDocument::isDebuggerVisible(){
    Scene* main = Engine::getScene();
    return main && main->getSystem<UIDocumentSystem>()->isDebuggerVisible();
}

Framebuffer* UIDocument::getTargetTexture() const{
    return scene->getSystem<UIDocumentSystem>()->getTargetTexture(entity);
}

// ---- phase 2 (p2-html, hook H4) ----

UIElement UIDocument::getDocumentElement() const{
    loadedDocument(scene, entity);
    return scene->getSystem<UIDocumentSystem>()->getDocumentBody(entity);
}

std::vector<htmlui::compat::Diagnostic> UIDocument::getDiagnostics() const{
    loadedDocument(scene, entity);
    return scene->getSystem<UIDocumentSystem>()->getDiagnostics(entity);
}

UIPrewarm UIDocument::prewarm(bool images) const{
    return UIPrewarm(HtmlUIPrewarm::prewarmDocument(loadedDocument(scene, entity), images));
}

HtmlUIRenderStats UIDocument::getRenderStats() const{
    return scene->getSystem<UIDocumentSystem>()->getRenderStats(entity);
}

void UIDocument::setColorScheme(const std::string& scheme){
    scene->getSystem<UIDocumentSystem>()->setColorScheme(entity, scheme);
}

void UIDocument::setReducedMotion(bool reduced){
    scene->getSystem<UIDocumentSystem>()->setReducedMotion(entity, reduced);
}

// ---- #258 ----

// #258's anchor: positions only (no state for CSS)
bool UIDocument::setWorldAnchor(const UIElement& element, Scene* targetScene, Entity target, Vector3 offset, Entity camera){
    std::string error;
    if (!scene->getSystem<UIDocumentSystem>()->setWorldAnchor(entity, element, targetScene, target, offset, camera, error)){
        Log::error("UIDocument.setWorldAnchor: %s", error.c_str());
        return false;
    }
    return true;
}

bool UIDocument::getWorldAnchorState(const UIElement& element, UIWorldAnchorState& out) const{
    return scene->getSystem<UIDocumentSystem>()->getWorldAnchorState(element, out);
}

bool UIDocument::setWorldAnchor(const UIElement& element, Scene* targetScene, Entity target, Vector3 offset, Entity camera,
                                const UIWorldAnchorOptions& options){
    std::string error;
    if (!scene->getSystem<UIDocumentSystem>()->setWorldAnchor(entity, element, targetScene, target, offset, camera, options, error)){
        Log::error("UIDocument.setWorldAnchor: %s", error.c_str());
        return false;
    }
    return true;
}

bool UIDocument::clearWorldAnchor(const UIElement& element){
    return scene->getSystem<UIDocumentSystem>()->clearWorldAnchor(element);
}

size_t UIDocument::getWorldAnchorCount() const{
    return scene->getSystem<UIDocumentSystem>()->getWorldAnchorCount(entity);
}

// ---- S93 R29 ----

UIStyleSheet UIDocument::addStyleSheet(const std::string& css, const std::string& name){
    UIStyleSheet sheet;
    std::shared_ptr<UIDocumentSystem> system = scene->getSystem<UIDocumentSystem>();
    sheet.system = system;
    sheet.entity = entity;
    sheet.id = system->addStyleSheet(entity, css, name, std::string());
    return sheet;
}

UIStyleSheet UIDocument::addStyleSheetFile(const std::string& path){
    UIStyleSheet sheet;
    std::shared_ptr<UIDocumentSystem> system = scene->getSystem<UIDocumentSystem>();
    sheet.system = system;
    sheet.entity = entity;
    sheet.id = path.empty() ? 0 : system->addStyleSheet(entity, std::string(), std::string(), path);
    if (!sheet.id)
        Log::error("[HTML UI] addStyleSheetFile: no path");
    return sheet;
}

bool UIStyleSheet::isValid() const{
    std::shared_ptr<UIDocumentSystem> owner = system.lock();
    return owner && owner->getStyleSheet(entity, id, nullptr, nullptr);
}

std::string UIStyleSheet::getName() const{
    std::string name;
    if (std::shared_ptr<UIDocumentSystem> owner = system.lock())
        owner->getStyleSheet(entity, id, nullptr, &name);
    return name;
}

bool UIStyleSheet::isEnabled() const{
    bool enabled = false;
    if (std::shared_ptr<UIDocumentSystem> owner = system.lock())
        owner->getStyleSheet(entity, id, &enabled, nullptr);
    return enabled;
}

void UIStyleSheet::setEnabled(bool enabled){
    if (std::shared_ptr<UIDocumentSystem> owner = system.lock())
        owner->setStyleSheetEnabled(entity, id, enabled);
}

void UIStyleSheet::remove(){
    if (std::shared_ptr<UIDocumentSystem> owner = system.lock())
        owner->removeStyleSheet(entity, id);
}
