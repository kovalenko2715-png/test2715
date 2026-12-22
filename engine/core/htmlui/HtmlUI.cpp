// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "htmlui/HtmlTextEffects.h"
#include "htmlui/UIParticleSystemElement.h"
#include "HtmlUI.h"

#include "HtmlUIContext.h"
#include "HtmlUIDependencies.h"
#include "HtmlUIImageCache.h"
#include "RmlFile.h"
#include "RmlFontEngine.h"
#include "RmlSystem.h"
#include "vector/UILottieElement.h"
#if JASPERENGINE_VIDEO
#include "media/UIVideoElement.h"
#endif
#include "controls/InputPrompt.h"
#include "controls/OnScreenControls.h"
#include "compat/runtime/RuntimeRegistry.h"
#include "widgets/WidgetsRuntime.h"
#include "htmlui/HtmlL10n.h"
#include "effects/EffectRegistry.h"
#include "effects/EffectSimulator.h"

#include "Engine.h"
#include "Log.h"
#include "util/LunaSVGRuntime.h"
#include "util/ThorVGRuntime.h"

#include <RmlUi/Core.h>
#ifdef JASPERENGINE_HTMLUI_DEBUGGER
#include <RmlUi/Debugger.h>
#endif

#include <algorithm>
#include <memory>
#include <set>
#include <vector>

using namespace jasperengine;

namespace {

    const char* viewDestroyedTag = "jasperengine::HtmlUI_onViewDestroyed";

    int referenceCount = 0;

#ifdef JASPERENGINE_HTMLUI_DEBUGGER
    bool debuggerInitialised = false;
#endif
    HtmlUIContext* debuggerContext = nullptr;
    bool debuggerVisible = false;

    // <video> without the video module: a plain element; the first one of each document (by its
    // source; "" for those a script creates) says why nothing plays. Its elements are new/delete, not
    // RmlUi's pool, which is gone when the instancer is released after Rml::Shutdown
    class VideoStubInstancer : public Rml::ElementInstancer {
    public:
        Rml::ElementPtr InstanceElement(Rml::Element* parent, const Rml::String& tag, const Rml::XMLAttributes& attributes) override {
            const Rml::ElementDocument* document = parent ? parent->GetOwnerDocument() : nullptr;
            const std::string source = document ? document->GetSourceURL() : std::string();
            if (warned.insert(source).second) {
                Log::warn("[HTML UI] the video module is not compiled into this build (JASPERENGINE_VIDEO is off): <video> in %s draws nothing. "
                          "The export keeps the module when the shipped files show a video use; Project Settings > Player > Always Include "
                          "Modules > Video keeps it in every build (Strip Engine Code off keeps every module)",
                          source.empty() ? "an element a script created" : source.c_str());
            }
            (void)attributes;
            return Rml::ElementPtr(new Rml::Element(tag));
        }

        void ReleaseElement(Rml::Element* element) override {
            delete element;
        }

    private:
        std::set<std::string> warned;
    };

    std::unique_ptr<VideoStubInstancer>& videoStubInstancer(){
        static std::unique_ptr<VideoStubInstancer> instancer;
        return instancer;
    }

    // leaked (#1072): a context destroyed by the exit handlers, after this would have been, still finds it
    std::vector<HtmlUIContext*>& registeredContexts(){
        static auto* contexts = new std::vector<HtmlUIContext*>();
        return *contexts;
    }

    // The view (and every GPU object with it) goes away before the scenes are destroyed:
    // contexts drop their textures and buffers, RmlUi rebuilds them lazily once it is back
    void onViewDestroyed(){
        if (referenceCount == 0)
            return;

        // a copy: a context may unregister while releasing
        std::vector<HtmlUIContext*> contexts = registeredContexts();
        for (HtmlUIContext* context : contexts){
            context->releaseGpuResources();
        }
        // phase 6: the stateful effects' images (their simulations restart when drawn next)
        htmlui::EffectStatePool::get().destroyAll();
        // S93: the shared images (after the contexts gave their handles back)
        HtmlUIImageCache::get().releaseGpuResources();

        // S93 R14: the glyph cache keeps its pages' texels; releaseGpuResources gave back the contexts'
        // textures of them (Rml::ReleaseTextures), made and uploaded again when text draws next
    }

    void subscribeViewDestroyed(){
        // Engine::clearAllSubscriptions (the editor stopping play mode) can drop it,
        // so every acquire puts it back (add() replaces a subscription with the same tag)
        Engine::onViewDestroyed.add(viewDestroyedTag, std::function<void()>(onViewDestroyed));
    }

}

bool HtmlUI::acquire(){
    if (referenceCount > 0){
        referenceCount++;
        subscribeViewDestroyed();
        return true;
    }

    // Rml::Shutdown clears the interfaces, so they are set again on every initialisation
    Rml::SetSystemInterface(&getSystemInterface());
    Rml::SetFileInterface(&getFileInterface());
    Rml::SetFontEngineInterface(&getFontEngine());

    if (!Rml::Initialise()){
        Log::error("[HTML UI] RmlUi could not be initialised");
        return false;
    }

    // Vector graphics: Rml::Initialise already registered the SVG plugin (RMLUI_SVG_PLUGIN,
    // LunaSVG), which needs the engine's fonts for <text>; <lottie> runs on ThorVG. RmlUi
    // forgets element instancers at shutdown, so the lottie one is registered every time.
    LunaSVGRuntime::ensureFonts();
    ThorVGRuntime::acquire();
    UILottieElement::registerInstancer();
#if JASPERENGINE_VIDEO
    UIVideoElement::registerInstancer();
#else
    registerVideoStubInstancer();
#endif
    UIParticleSystemElement::registerInstancer();
    // text-effect (per-character animation): the fork's text effect provider
    htmlui::HtmlTextEffects::install();
    // the on-screen controls (ui-multitouch): <onscreen-stick>, <onscreen-button>, <touch-area>
    UIOnScreenControl::registerInstancers();
    // <input-prompt>: an action's binding for the input scheme in use
    UIInputPrompt::registerInstancer();
    // the compat layer's runtime emulations (phase-2 hook H1), before any document loads
    htmlui::compat::registerRuntime();
    // the S17 widgets: virtual views, markdown, tooltips, drag and drop
    htmlui::WidgetsRuntime::registerAll();
    // game-ui-localization.md: keyed elements (data-l10n-*) as RmlUi makes them
    htmlui::HtmlL10n::install();
    // the UI effects (phase 5): their typed instancers, property parsers and runtime plugin
    htmlui::EffectRegistry::get().initialise();

    referenceCount = 1;
    subscribeViewDestroyed();

    return true;
}

void HtmlUI::release(){
    if (referenceCount <= 0){
        Log::warn("[HTML UI] HtmlUI::release called without a matching acquire");
        return;
    }

    referenceCount--;
    if (referenceCount > 0)
        return;

    if (!registeredContexts().empty()){
        Log::error("[HTML UI] %u HTML UI context(s) still alive when RmlUi shuts down", (unsigned int)registeredContexts().size());
    }

#ifdef JASPERENGINE_HTMLUI_DEBUGGER
    if (debuggerInitialised){
        Rml::Debugger::Shutdown();
        debuggerInitialised = false;
    }
#endif
    debuggerContext = nullptr;
    debuggerVisible = false;

    htmlui::HtmlTextEffects::uninstall();
    Rml::Shutdown();

    // after Rml::Shutdown: the documents (and their ThorVG animations) are gone
    UILottieElement::releaseInstancer();
#if JASPERENGINE_VIDEO
    UIVideoElement::releaseInstancer();
#endif
    videoStubInstancer().reset();
    UIParticleSystemElement::releaseInstancer();
    UIOnScreenControl::releaseInstancers();
    UIInputPrompt::releaseInstancer();
    htmlui::compat::releaseRuntime();
    htmlui::WidgetsRuntime::releaseAll();
    htmlui::HtmlL10n::uninstall();
    htmlui::EffectRegistry::get().shutdown();
    ThorVGRuntime::release();

    Engine::onViewDestroyed.remove(viewDestroyedTag);
    // the shared images stay for the next documents: the cache hears a view loss from now on
    HtmlUIImageCache::get().watchViewLoss();
}

void HtmlUI::registerVideoStubInstancer(){
    videoStubInstancer() = std::make_unique<VideoStubInstancer>();
    Rml::Factory::RegisterElementInstancer("video", videoStubInstancer().get());
}

bool HtmlUI::isInitialized(){
    return referenceCount > 0;
}

int HtmlUI::getReferenceCount(){
    return referenceCount;
}

bool HtmlUI::loadFontFace(const std::string& path, bool fallback, const std::string& family, int weight, bool italic){
    if (path.empty()){
        Log::error("[HTML UI] loadFontFace: empty font path");
        return false;
    }

    const Rml::Style::FontWeight fontWeight = (weight > 0) ? (Rml::Style::FontWeight)std::min(weight, 1000) : Rml::Style::FontWeight::Auto;

    // Faces live in the engine's FontRegistry, not in RmlUi, so they can be loaded
    // before the first document initialises RmlUi
    if (family.empty()){
        return getFontEngine().LoadFontFace(path, 0, fallback, fontWeight);
    }

    const Rml::Style::FontStyle style = italic ? Rml::Style::FontStyle::Italic : Rml::Style::FontStyle::Normal;
    return getFontEngine().LoadFontFace(path, 0, family, style, fontWeight, fallback);
}

size_t HtmlUI::releaseImage(const std::string& path){
    const std::string file = normalizeHtmlUIPath(path.substr(0, path.find_first_of("?#")));
    // the cached images go first, so the textures released below are destroyed, not kept in the cache's LRU
    HtmlUIImageCache::get().invalidate(file);
    if (!isInitialized())
        return 0;
    // RmlUi knows a texture by the source it was asked for, as written: the path of an .rml document's image, an asset://
    // URL from the compat layer, either with a query (the sampling filter of image-rendering, an SVG scale) or a region
    size_t released = 0;
    for (const Rml::String& source : Rml::GetTextureSourceList()){
        if (normalizeHtmlUIPath(source.substr(0, source.find_first_of("?#"))) == file && Rml::ReleaseTexture(source))
            released++;
    }
    return released;
}

RmlSystem& HtmlUI::getSystemInterface(){
    // function-local statics: they outlive Rml::Shutdown(), which still logs through them
    static RmlSystem systemInterface;
    return systemInterface;
}

RmlFile& HtmlUI::getFileInterface(){
    static RmlFile fileInterface;
    return fileInterface;
}

RmlFontEngine& HtmlUI::getFontEngine(){
    static RmlFontEngine fontEngine;
    return fontEngine;
}

const std::vector<HtmlUIContext*>& HtmlUI::getContexts(){
    return registeredContexts();
}

void HtmlUI::registerContext(HtmlUIContext* context){
    if (!context)
        return;

    std::vector<HtmlUIContext*>& contexts = registeredContexts();
    if (std::find(contexts.begin(), contexts.end(), context) == contexts.end()){
        contexts.push_back(context);
    }
}

void HtmlUI::unregisterContext(HtmlUIContext* context){
    std::vector<HtmlUIContext*>& contexts = registeredContexts();
    contexts.erase(std::remove(contexts.begin(), contexts.end(), context), contexts.end());

    if (context && context == debuggerContext){
        setDebuggerContext(nullptr, false);
    }
}

size_t HtmlUI::getContextCount(){
    return registeredContexts().size();
}

void HtmlUI::setDebuggerContext(HtmlUIContext* context, bool visible){
#ifndef JASPERENGINE_HTMLUI_DEBUGGER
    (void)visible;
    if (context){
        Log::warn("[HTML UI] the RmlUi debugger is not compiled into this build (JASPERENGINE_HTMLUI_DEBUGGER)");
    }
    debuggerContext = nullptr;
    debuggerVisible = false;
#else
    Rml::Context* rmlContext = context ? context->getRmlContext() : nullptr;

    if (!rmlContext){
        if (context){
            Log::warn("[HTML UI] the debugger needs a created HTML UI context");
        }
        if (debuggerInitialised){
            Rml::Debugger::Shutdown();
            debuggerInitialised = false;
        }
        debuggerContext = nullptr;
        debuggerVisible = false;
        return;
    }

    if (!isInitialized()){
        Log::warn("[HTML UI] the debugger needs RmlUi to be initialised");
        return;
    }

    // the debugger is drawn in its host context and inspects that same context; moving it
    // to another one means loading it again there
    if (debuggerInitialised && debuggerContext != context){
        Rml::Debugger::Shutdown();
        debuggerInitialised = false;
    }

    if (!debuggerInitialised){
        if (!Rml::Debugger::Initialise(rmlContext)){
            Log::error("[HTML UI] the RmlUi debugger could not be initialised");
            debuggerContext = nullptr;
            debuggerVisible = false;
            return;
        }
        debuggerInitialised = true;
    }

    debuggerContext = context;
    debuggerVisible = visible;
    Rml::Debugger::SetVisible(visible);
#endif
}

HtmlUIContext* HtmlUI::getDebuggerContext(){
    return debuggerContext;
}

bool HtmlUI::isDebuggerVisible(){
    return debuggerContext && debuggerVisible;
}

bool HtmlUI::isDebuggerCompiled(){
#ifdef JASPERENGINE_HTMLUI_DEBUGGER
    return true;
#else
    return false;
#endif
}
