// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
// The Android editor host: the same Backend contract the Linux/Windows/macOS backends
// implement (editor/Backend.h), over a GameActivity window instead of a desktop one.
// One EGL/GLES3 context serves the editor's ImGui renderer and the engine's sokol
// rendering; the window surface is destroyed and recreated across pause/resume while
// the context (and with it every GL object) survives, as in the game player's
// NativeEngine. There is no OS cursor, no multi-viewport and no native menu here:
// touch, stylus, a connected mouse and a hardware keyboard feed ImGui directly.
//
// The session runs once per process: android_main drives Backend::init() to the end
// and exits the process, so a recreated activity starts from a clean static App.

#include "AppSettings.h"
#include "Backend.h"
#include "EditorFrame.h"
#include "EditorHost.h"
#include "HostServicesAndroid.h"
#include "Out.h"
#include "renderer/Renderer.h"
#include "util/DoubleClicks.h"
#include "util/PointerGestures.h"

#include "AndroidTextInput.h"
#include "Engine.h"
#include "HostServices.h"
#include "MicrophoneAndroid.h"
#include "Log.h"
#include "System.h"
#include "hub/ProjectHubWindow.h"
#include "render/GpuWorkerContext.h"
#include "render/SystemRender.h"
#include "tilemap/TilesetEdit.h"
#include "titleart/fonts/WebFontDecode.h"

#include "imgui_impl_android.h"
#include "imgui_internal.h"

#include <game-activity/GameActivity.h>
#include <game-activity/native_app_glue/android_native_app_glue.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/input.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_window.h>
#include <sys/system_properties.h>
#include <unistd.h>
#include <linux/input-event-codes.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <cfloat>
#include <chrono>
#include <climits>
#include <ctime>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

constexpr const char* ANDROID_EDITOR_LOG_TAG = "BlaftErginEditor";

#define BLAFT_LOG(...) __android_log_print(ANDROID_LOG_INFO, ANDROID_EDITOR_LOG_TAG, __VA_ARGS__)
#define BLAFT_LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, ANDROID_EDITOR_LOG_TAG, __VA_ARGS__)

// Back (the system gesture/button, delivered by the activity's back callback as a JNI
// call) and the IME's action key (an looper command): both become ImGui key events on
// the next frame, on this thread.
std::atomic<bool> gAndroidEditorBackPressed{false};
std::atomic<bool> gAndroidEditorActionPending{false};
std::atomic<bool> gAndroidEditorSessionRunning{false};

struct AndroidEditorState {
    android_app* app = nullptr;
    JNIEnv* env = nullptr;
    std::string internalDataPath;

    bool shouldClose = false;
    bool hasWindow = false;
    bool focused = false;
    bool visible = false;

    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    // a 1x1 pbuffer of the context's config: keeps the context current (and its GL
    // objects valid) while the window surface is gone, as NativeEngine does
    EGLSurface releaseSurface = EGL_NO_SURFACE;

    int windowWidth = 0;
    int windowHeight = 0;
    double frameTime = 0.0;
    float penPressureValue = -1.0f;
    float dpiScale = 1.0f;
    float densityScale = 1.0f;
    bool redrawRequested = false;

    // live touch pointers by id, for two-finger pinch/pan gestures (mouse feeding
    // pauses while two are down; PointerGestures carries the gesture instead)
    std::map<int32_t, ImVec2> touchPointers;
    bool pinching = false;
    float pinchDistance = 0.0f;
    float pinchMidX = 0.0f, pinchMidY = 0.0f;
    // one-finger drag-to-scroll over scrollable windows (the hub's pages have no
    // wheel on a phone): past a small threshold the press is released and the
    // drag feeds wheel deltas instead
    bool dragScrolling = false;
    float dragStartX = 0.0f, dragStartY = 0.0f;
    float dragLastX = 0.0f, dragLastY = 0.0f;
    float dragScrollDeltaY = 0.0f;

    MouseMode gameMouseMode = MouseMode::NORMAL;
    bool mouseControlSuspended = false;
    bool gameCursorInSceneRect = false;

    bool softKeyboardShown = false;
    bool wantTextInputLast = false;
    bool backEscapeReleasePending = false;
    bool portraitKnown = false;
    bool portrait = false;

    android::ComponentTextInput imeText;
    android::ImeEditorInfoCache imeEditorInfo;

    std::unique_ptr<editor::Renderer> renderer;
    editor::EditorFrame editorFrame;
};

AndroidEditorState* gAndroidEditor = nullptr;

double androidEditorMonotonicSeconds() {
    timespec time{};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return static_cast<double>(time.tv_sec) + static_cast<double>(time.tv_nsec) / 1000000000.0;
}

bool androidEditorCreateSurface(AndroidEditorState& state) {
    if (state.surface != EGL_NO_SURFACE || !state.app->window || state.display == EGL_NO_DISPLAY) {
        return state.surface != EGL_NO_SURFACE;
    }
    EGLint format = 0;
    eglGetConfigAttrib(state.display, state.config, EGL_NATIVE_VISUAL_ID, &format);
    ANativeWindow_setBuffersGeometry(state.app->window, 0, 0, format);
    state.surface = eglCreateWindowSurface(state.display, state.config, state.app->window, nullptr);
    if (state.surface == EGL_NO_SURFACE) {
        BLAFT_LOG_ERROR("eglCreateWindowSurface failed, EGL error %d", eglGetError());
        return false;
    }
    return true;
}

bool androidEditorMakeCurrent(AndroidEditorState& state) {
    if (state.display == EGL_NO_DISPLAY || state.context == EGL_NO_CONTEXT) {
        return false;
    }
    if (state.surface != EGL_NO_SURFACE) {
        return eglMakeCurrent(state.display, state.surface, state.surface, state.context) == EGL_TRUE;
    }
    if (state.releaseSurface == EGL_NO_SURFACE) {
        EGLint surfaceType = 0;
        eglGetConfigAttrib(state.display, state.config, EGL_SURFACE_TYPE, &surfaceType);
        if (surfaceType & EGL_PBUFFER_BIT) {
            const EGLint attribs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
            state.releaseSurface = eglCreatePbufferSurface(state.display, state.config, attribs);
        }
    }
    if (state.releaseSurface != EGL_NO_SURFACE &&
            eglMakeCurrent(state.display, state.releaseSurface, state.releaseSurface, state.context) == EGL_TRUE) {
        return true;
    }
    const char* extensions = eglQueryString(state.display, EGL_EXTENSIONS);
    if (extensions && std::strstr(extensions, "EGL_KHR_surfaceless_context") &&
            eglMakeCurrent(state.display, EGL_NO_SURFACE, EGL_NO_SURFACE, state.context) == EGL_TRUE) {
        return true;
    }
    BLAFT_LOG_ERROR("no surface to make the editor context current, EGL error %d", eglGetError());
    return false;
}

void androidEditorDestroySurface(AndroidEditorState& state) {
    if (state.surface != EGL_NO_SURFACE) {
        eglMakeCurrent(state.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(state.display, state.surface);
        state.surface = EGL_NO_SURFACE;
    }
    // the context stays current (on the release surface) for GL work while hidden
    androidEditorMakeCurrent(state);
}

// The shader creation's worker context (spec S32), sharing the editor context: the
// EGL twin of NativeEngine's EglWorkerContext and of the Linux backend's GLX one.
class AndroidEditorEglWorkerContext : public jasperengine::GpuWorkerContext {
public:
    static std::unique_ptr<jasperengine::GpuWorkerContext> create(EGLDisplay display, EGLConfig config, EGLContext share) {
        const EGLint attribList[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        EGLContext context = eglCreateContext(display, config, share, attribList);
        if (context == EGL_NO_CONTEXT) {
            BLAFT_LOG_ERROR("EGL: no worker context in the editor context's share group, EGL error %d", eglGetError());
            return nullptr;
        }
        EGLSurface surface = EGL_NO_SURFACE;
        EGLint surfaceType = 0;
        eglGetConfigAttrib(display, config, EGL_SURFACE_TYPE, &surfaceType);
        if (surfaceType & EGL_PBUFFER_BIT) {
            const EGLint attribs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
            surface = eglCreatePbufferSurface(display, config, attribs);
        }
        if (surface == EGL_NO_SURFACE) {
            const char* extensions = eglQueryString(display, EGL_EXTENSIONS);
            if (!extensions || !std::strstr(extensions, "EGL_KHR_surfaceless_context")) {
                eglDestroyContext(display, context);
                BLAFT_LOG_ERROR("EGL: no surface for the worker context");
                return nullptr;
            }
        }
        return std::unique_ptr<jasperengine::GpuWorkerContext>(new AndroidEditorEglWorkerContext(display, context, surface));
    }

    ~AndroidEditorEglWorkerContext() override {
        if (surface != EGL_NO_SURFACE)
            eglDestroySurface(display, surface);
        eglDestroyContext(display, context);
    }

    bool makeCurrent() override {
        return eglMakeCurrent(display, surface, surface, context) == EGL_TRUE;
    }

    void release() override {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglReleaseThread();
    }

private:
    AndroidEditorEglWorkerContext(EGLDisplay displayValue, EGLContext contextValue, EGLSurface surfaceValue)
        : display(displayValue), context(contextValue), surface(surfaceValue) {}

    EGLDisplay display;
    EGLContext context;
    EGLSurface surface;
};

bool androidEditorCreateContext() {
    AndroidEditorState& state = *gAndroidEditor;
    state.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (state.display == EGL_NO_DISPLAY) {
        BLAFT_LOG_ERROR("eglGetDisplay failed");
        return false;
    }
    if (eglInitialize(state.display, nullptr, nullptr) != EGL_TRUE) {
        BLAFT_LOG_ERROR("eglInitialize failed, EGL error %d", eglGetError());
        return false;
    }

    auto chooseConfig = [&](EGLint depthSize) {
        const EGLint attribs[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_BLUE_SIZE, 8,
            EGL_GREEN_SIZE, 8,
            EGL_RED_SIZE, 8,
            EGL_DEPTH_SIZE, depthSize,
            EGL_NONE
        };
        EGLint count = 0;
        return eglChooseConfig(state.display, attribs, &state.config, 1, &count) == EGL_TRUE && count > 0;
    };
    if (!chooseConfig(24) && !chooseConfig(16)) {
        BLAFT_LOG_ERROR("no EGL config for OpenGL ES 3");
        return false;
    }

    // a config without stencil: what needs it draws offscreen instead (as the player)
    EGLint stencilSize = 0;
    eglGetConfigAttrib(state.display, state.config, EGL_STENCIL_SIZE, &stencilSize);
    SystemRender::setSwapchainStencil(stencilSize > 0);

    if (!androidEditorCreateSurface(state)) {
        return false;
    }

    const EGLint contextAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    state.context = eglCreateContext(state.display, state.config, EGL_NO_CONTEXT, contextAttribs);
    if (state.context == EGL_NO_CONTEXT) {
        BLAFT_LOG_ERROR("eglCreateContext (ES 3) failed, EGL error %d", eglGetError());
        return false;
    }
    if (!eglMakeCurrent(state.display, state.surface, state.surface, state.context)) {
        BLAFT_LOG_ERROR("eglMakeCurrent failed, EGL error %d", eglGetError());
        return false;
    }
    const EGLDisplay display = state.display;
    const EGLConfig config = state.config;
    const EGLContext share = state.context;
    jasperengine::setGpuWorkerContextFactory([display, config, share]() {
        return AndroidEditorEglWorkerContext::create(display, config, share);
    });
    return true;
}

void androidEditorDestroyContext() {
    AndroidEditorState& state = *gAndroidEditor;
    jasperengine::setGpuWorkerContextFactory(nullptr);
    eglMakeCurrent(state.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (state.surface != EGL_NO_SURFACE) {
        eglDestroySurface(state.display, state.surface);
        state.surface = EGL_NO_SURFACE;
    }
    if (state.releaseSurface != EGL_NO_SURFACE) {
        eglDestroySurface(state.display, state.releaseSurface);
        state.releaseSurface = EGL_NO_SURFACE;
    }
    if (state.context != EGL_NO_CONTEXT) {
        eglDestroyContext(state.display, state.context);
        state.context = EGL_NO_CONTEXT;
    }
    if (state.display != EGL_NO_DISPLAY) {
        eglTerminate(state.display);
        state.display = EGL_NO_DISPLAY;
    }
    state.config = nullptr;
}

editor::RendererPlatform androidEditorRendererPlatform() {
    editor::RendererPlatform platform;
    platform.createContext = androidEditorCreateContext;
    platform.destroyContext = androidEditorDestroyContext;
    platform.makeCurrent = [](ImGuiViewport*) {
        if (gAndroidEditor && !androidEditorMakeCurrent(*gAndroidEditor))
            BLAFT_LOG_ERROR("could not activate the editor GL context");
    };
    platform.swapBuffers = [](ImGuiViewport*) {
        AndroidEditorState& state = *gAndroidEditor;
        if (state.display != EGL_NO_DISPLAY && state.surface != EGL_NO_SURFACE)
            eglSwapBuffers(state.display, state.surface);
    };
    platform.setSwapInterval = [](int interval) {
        AndroidEditorState& state = *gAndroidEditor;
        if (state.display != EGL_NO_DISPLAY)
            eglSwapInterval(state.display, interval);
    };
    platform.getProcAddress = [](const char* name) {
        return reinterpret_cast<editor::GLProc>(eglGetProcAddress(name));
    };
    platform.hasResetNotification = []() { return false; };
    platform.glslVersion = "#version 300 es";
    platform.supportsViewports = false;
    return platform;
}

float androidEditorUiScale() {
    // the display density as a scale over the 160 dpi baseline (the desktop backends'
    // Xft.dpi / 96): App multiplies its saved UI scale and dock layout by it
    const float dpi = HostServices::screenDpi();
    if (dpi <= 0.0f) return 1.0f;
    return std::clamp(dpi / 160.0f, 1.0f, 4.0f);
}

// The effective monitor scale: the density scale, lowered when the window is
// narrower than a desktop editor's design width (a phone in portrait is ~1080
// physical px; at the full density scale that is ~400 design units, where the
// desktop dock shares squeeze the scene out and inspector fields clip). The
// target is a design width per orientation; text stays physical-readable
// because the panel's pixels per design unit only ever go down to 1.
float androidEditorEffectiveScale(AndroidEditorState& state) {
    const float density = state.densityScale > 0.0f ? state.densityScale : 1.0f;
    if (!state.hasWindow || !state.app->window) return density;
    const int width = ANativeWindow_getWidth(state.app->window);
    const int height = ANativeWindow_getHeight(state.app->window);
    if (width <= 0 || height <= 0) return density;
    const float targetDesignWidth = height > width ? 760.0f : 1150.0f;
    const float byWidth = static_cast<float>(width) / targetDesignWidth;
    return std::clamp(std::min(density, byWidth), 1.0f, density);
}

void androidEditorClipboardSet(ImGuiContext*, const char* text) {
    if (text) androidhost::setClipboardText(text);
}

const char* androidEditorClipboardGet(ImGuiContext*) {
    static std::string clipboard;
    clipboard = androidhost::getClipboardText();
    return clipboard.c_str();
}

ImVec2 androidEditorCurrentWindowSize() {
    AndroidEditorState& state = *gAndroidEditor;
    if (state.surface != EGL_NO_SURFACE && state.display != EGL_NO_DISPLAY) {
        EGLint width = 0;
        EGLint height = 0;
        eglQuerySurface(state.display, state.surface, EGL_WIDTH, &width);
        eglQuerySurface(state.display, state.surface, EGL_HEIGHT, &height);
        if (width > 0 && height > 0)
            return ImVec2(static_cast<float>(width), static_cast<float>(height));
    }
    if (state.hasWindow && state.app->window) {
        return ImVec2(static_cast<float>(ANativeWindow_getWidth(state.app->window)),
                      static_cast<float>(ANativeWindow_getHeight(state.app->window)));
    }
    return ImVec2(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight));
}

void androidEditorUpdateMonitors() {
    ImGuiPlatformIO& platformIo = ImGui::GetPlatformIO();
    platformIo.Monitors.resize(0);
    const ImVec2 size = androidEditorCurrentWindowSize();
    ImGuiPlatformMonitor monitor;
    monitor.MainPos = monitor.WorkPos = ImVec2(0.0f, 0.0f);
    monitor.MainSize = monitor.WorkSize = size;
    monitor.DpiScale = gAndroidEditor->dpiScale;
    platformIo.Monitors.push_back(monitor);
}

bool androidEditorInitImGuiPlatform() {
    AndroidEditorState& state = *gAndroidEditor;
    ImGuiIO& io = ImGui::GetIO();
    IM_ASSERT(io.BackendPlatformUserData == nullptr);
    io.BackendPlatformUserData = &state;
    io.BackendPlatformName = "imgui_impl_android_editor";
    // no OS cursor to shape on a touch host; ImGui must not try to change one
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    // a finger double-tap is slower than a mouse double-click: widen its window
    // so double-tap-to-open (folders, assets) registers at human tap speed
    io.MouseDoubleClickTime = 0.5;

    ImGuiPlatformIO& platformIo = ImGui::GetPlatformIO();
    platformIo.Platform_SetClipboardTextFn = androidEditorClipboardSet;
    platformIo.Platform_GetClipboardTextFn = androidEditorClipboardGet;
    // no Platform_CreateWindow & friends: one surface, no detachable viewports
    // (supportsViewports() is false, so App keeps ImGui's viewport config off too)

    // ImGui_ImplAndroid_NewFrame reads the ANativeWindow every frame; it is only
    // called while a window is held (see androidEditorNewFramePlatform).
    ImGui_ImplAndroid_Init(state.app->window);
    androidEditorUpdateMonitors();
    return true;
}

void androidEditorShutdownImGuiPlatform() {
    ImGuiIO& io = ImGui::GetIO();
    ImGuiPlatformIO& platformIo = ImGui::GetPlatformIO();
    platformIo.Platform_SetClipboardTextFn = nullptr;
    platformIo.Platform_GetClipboardTextFn = nullptr;
    platformIo.Monitors.clear();
    ImGui_ImplAndroid_Shutdown();
    io.BackendPlatformName = nullptr;
    io.BackendPlatformUserData = nullptr;
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
}

// Android keycode to ImGui key (the editor's keys, not the game's D_KEY_*): the
// mapping NativeEngine keeps for the player, retargeted at ImGuiKey.
ImGuiKey androidEditorImGuiKey(int32_t keyCode, int32_t scanCode) {
    if (keyCode >= AKEYCODE_A && keyCode <= AKEYCODE_Z)
        return static_cast<ImGuiKey>(ImGuiKey_A + (keyCode - AKEYCODE_A));
    if (keyCode >= AKEYCODE_0 && keyCode <= AKEYCODE_9)
        return static_cast<ImGuiKey>(ImGuiKey_0 + (keyCode - AKEYCODE_0));
    if (keyCode >= AKEYCODE_F1 && keyCode <= AKEYCODE_F12)
        return static_cast<ImGuiKey>(ImGuiKey_F1 + (keyCode - AKEYCODE_F1));
    if (keyCode >= AKEYCODE_NUMPAD_0 && keyCode <= AKEYCODE_NUMPAD_9)
        return static_cast<ImGuiKey>(ImGuiKey_Keypad0 + (keyCode - AKEYCODE_NUMPAD_0));
    switch (keyCode) {
        case AKEYCODE_SPACE: return ImGuiKey_Space;
        case AKEYCODE_APOSTROPHE: return ImGuiKey_Apostrophe;
        case AKEYCODE_COMMA: return ImGuiKey_Comma;
        case AKEYCODE_MINUS: return ImGuiKey_Minus;
        case AKEYCODE_PERIOD: return ImGuiKey_Period;
        case AKEYCODE_SLASH: return ImGuiKey_Slash;
        case AKEYCODE_SEMICOLON: return ImGuiKey_Semicolon;
        case AKEYCODE_EQUALS: return ImGuiKey_Equal;
        case AKEYCODE_LEFT_BRACKET: return ImGuiKey_LeftBracket;
        case AKEYCODE_BACKSLASH: return ImGuiKey_Backslash;
        case AKEYCODE_RIGHT_BRACKET: return ImGuiKey_RightBracket;
        case AKEYCODE_GRAVE: return ImGuiKey_GraveAccent;
        case AKEYCODE_ESCAPE: return ImGuiKey_Escape;
        case AKEYCODE_ENTER: return ImGuiKey_Enter;
        case AKEYCODE_TAB: return ImGuiKey_Tab;
        case AKEYCODE_DEL: return ImGuiKey_Backspace;
        case AKEYCODE_INSERT: return ImGuiKey_Insert;
        case AKEYCODE_FORWARD_DEL: return ImGuiKey_Delete;
        case AKEYCODE_DPAD_RIGHT: return ImGuiKey_RightArrow;
        case AKEYCODE_DPAD_LEFT: return ImGuiKey_LeftArrow;
        case AKEYCODE_DPAD_DOWN: return ImGuiKey_DownArrow;
        case AKEYCODE_DPAD_UP: return ImGuiKey_UpArrow;
        case AKEYCODE_DPAD_CENTER: return ImGuiKey_Enter;
        case AKEYCODE_PAGE_UP: return ImGuiKey_PageUp;
        case AKEYCODE_PAGE_DOWN: return ImGuiKey_PageDown;
        case AKEYCODE_MOVE_HOME: return ImGuiKey_Home;
        case AKEYCODE_MOVE_END: return ImGuiKey_End;
        case AKEYCODE_CAPS_LOCK: return ImGuiKey_CapsLock;
        case AKEYCODE_SCROLL_LOCK: return ImGuiKey_ScrollLock;
        case AKEYCODE_NUM_LOCK: return ImGuiKey_NumLock;
        case AKEYCODE_SYSRQ: return ImGuiKey_PrintScreen;
        case AKEYCODE_BREAK: return ImGuiKey_Pause;
        case AKEYCODE_NUMPAD_DOT: return ImGuiKey_KeypadDecimal;
        case AKEYCODE_NUMPAD_DIVIDE: return ImGuiKey_KeypadDivide;
        case AKEYCODE_NUMPAD_MULTIPLY: return ImGuiKey_KeypadMultiply;
        case AKEYCODE_NUMPAD_SUBTRACT: return ImGuiKey_KeypadSubtract;
        case AKEYCODE_NUMPAD_ADD: return ImGuiKey_KeypadAdd;
        case AKEYCODE_NUMPAD_ENTER: return ImGuiKey_KeypadEnter;
        case AKEYCODE_NUMPAD_EQUALS: return ImGuiKey_KeypadEqual;
        case AKEYCODE_SHIFT_LEFT: return ImGuiKey_LeftShift;
        case AKEYCODE_CTRL_LEFT: return ImGuiKey_LeftCtrl;
        case AKEYCODE_ALT_LEFT: return ImGuiKey_LeftAlt;
        case AKEYCODE_META_LEFT: return ImGuiKey_LeftSuper;
        case AKEYCODE_SHIFT_RIGHT: return ImGuiKey_RightShift;
        case AKEYCODE_CTRL_RIGHT: return ImGuiKey_RightCtrl;
        case AKEYCODE_ALT_RIGHT: return ImGuiKey_RightAlt;
        case AKEYCODE_META_RIGHT: return ImGuiKey_RightSuper;
        case AKEYCODE_MENU: return ImGuiKey_Menu;
        case AKEYCODE_BACK: return ImGuiKey_Escape;
        default: break;
    }
    // F13.. exist only as evdev scan codes before Android 16 (as in NativeEngine)
    if (scanCode >= KEY_F13 && scanCode <= KEY_F24)
        return static_cast<ImGuiKey>(ImGuiKey_F13 + (scanCode - KEY_F13));
    return ImGuiKey_None;
}

void androidEditorSyncModifiers(ImGuiIO& io, int32_t metaState) {
    io.AddKeyEvent(ImGuiMod_Ctrl, (metaState & AMETA_CTRL_ON) != 0);
    io.AddKeyEvent(ImGuiMod_Shift, (metaState & AMETA_SHIFT_ON) != 0);
    io.AddKeyEvent(ImGuiMod_Alt, (metaState & AMETA_ALT_ON) != 0);
    io.AddKeyEvent(ImGuiMod_Super, (metaState & AMETA_META_ON) != 0);
}

float androidEditorPointerPressure(const GameActivityPointerAxes& pointer) {
    const int32_t tool = GameActivityPointerAxes_getToolType(&pointer);
    if (tool != AMOTION_EVENT_TOOL_TYPE_STYLUS && tool != AMOTION_EVENT_TOOL_TYPE_ERASER)
        return -1.0f;
    return std::clamp(GameActivityPointerAxes_getPressure(&pointer), 0.0f, 1.0f);
}

void androidEditorSetImeText(AndroidEditorState& state, const std::u32string& codepoints) {
    int32_t utf16Length = 0;
    const std::string buffer = android::codepointsToModifiedUtf8(codepoints, utf16Length);
    GameTextInputState inputState{};
    inputState.text_UTF8 = buffer.data();
    inputState.text_length = static_cast<int32_t>(buffer.length());
    inputState.selection.start = 0;
    inputState.selection.end = 0;
    inputState.composingRegion.start = -1;
    inputState.composingRegion.end = -1;
    GameActivity_setTextInputState(state.app->activity, &inputState);
}

void androidEditorShowSoftKeyboard(AndroidEditorState& state, bool show) {
    if (show == state.softKeyboardShown) return;
    state.softKeyboardShown = show;
    if (show) {
        // a plain text field until a field asks for its own kind: ImGui exposes no
        // per-field traits, so the keyboard stays the default text one
        const android::EditorInfo info = android::editorInfoOf(TextEntryTraits());
        if (state.imeEditorInfo.changes(info)) {
            GameActivity_setImeEditorInfo(state.app->activity, static_cast<GameTextInputType>(info.inputType),
                                          static_cast<GameTextInputActionType>(info.imeOptions & android::IME_MASK_ACTION),
                                          static_cast<GameTextInputImeOptions>(info.imeOptions));
            GameActivity_restartInput(state.app->activity);
        }
        // the field starts empty in the IME: what is typed diffs from nothing, and
        // ImGui places it at its caret (the end of a just-focused field)
        state.imeText.reset(std::u32string());
        androidEditorSetImeText(state, std::u32string());
        GameActivity_showSoftInput(state.app->activity, 0);
    } else {
        GameActivity_hideSoftInput(state.app->activity, 0);
    }
}

void androidEditorApplyTextInputState(AndroidEditorState& state) {
    GameActivity_getTextInputState(state.app->activity, [](void* context, const GameTextInputState* textState) {
        auto& editorState = *static_cast<AndroidEditorState*>(context);
        if (!textState) return;
        const std::u16string units = android::decodeModifiedUtf8(textState->text_UTF8, textState->text_length);
        const android::TextEdit edit = editorState.imeText.update(units);
        ImGuiIO& io = ImGui::GetIO();
        for (size_t i = 0; i < edit.backspaces; ++i) {
            io.AddKeyEvent(ImGuiKey_Backspace, true);
            io.AddKeyEvent(ImGuiKey_Backspace, false);
        }
        for (char32_t typed : edit.typed) {
            if (typed != 0)
                io.AddInputCharacter(static_cast<unsigned int>(typed));
        }
    }, &state);
}

// One-finger drag-to-scroll eligibility (last frame's hovered window): a hub page
// or any scrollbar-bearing panel, never a Scene/Game view (its drags move objects
// and cameras) and never while an item (a button, a slider) holds the pointer.
bool androidEditorDragScrollEligible() {
    if (ImGui::IsAnyItemActive()) return false;
    ImGuiContext* context = ImGui::GetCurrentContext();
    ImGuiWindow* window = context ? context->HoveredWindow : nullptr;
    if (!window) return false;
    const char* name = window->Name;
    if (std::strstr(name, "Scene") != nullptr || std::strstr(name, "Game") != nullptr) return false;
    if (std::strstr(name, "hub") != nullptr || std::strstr(name, "Project Hub") != nullptr) return true;
    return window->ScrollbarY;
}

void androidEditorPollInput(AndroidEditorState& state) {
    ImGuiIO& io = ImGui::GetIO();

    // Back (activity callback, Android 16 sends no Back key): Escape, released next frame
    if (state.backEscapeReleasePending) {
        io.AddKeyEvent(ImGuiKey_Escape, false);
        state.backEscapeReleasePending = false;
    }
    if (gAndroidEditorBackPressed.exchange(false)) {
        io.AddKeyEvent(ImGuiKey_Escape, true);
        state.backEscapeReleasePending = true;
    }

    android_input_buffer* inputBuffer = android_app_swap_input_buffers(state.app);
    if (inputBuffer == nullptr) {
        return;
    }

    if (inputBuffer->keyEventsCount != 0) {
        for (uint64_t i = 0; i < inputBuffer->keyEventsCount; ++i) {
            GameActivityKeyEvent* keyEvent = &inputBuffer->keyEvents[i];
            // gamepad navigation of the editor UI is not wired yet; those keys stay
            // unhandled here (ImGui's gamepad backend comes with the mobile layout pass)
            if ((keyEvent->source & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD ||
                    (keyEvent->source & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK) {
                continue;
            }
            androidEditorSyncModifiers(io, keyEvent->metaState);
            const bool down = keyEvent->action == AKEY_EVENT_ACTION_DOWN;
            const bool up = keyEvent->action == AKEY_EVENT_ACTION_UP;
            if (!down && !up) continue;

            // some IMEs deliver the soft-keyboard backspace as Back (as in the player)
            if (keyEvent->keyCode == AKEYCODE_BACK && (keyEvent->flags & AKEY_EVENT_FLAG_SOFT_KEYBOARD)) {
                io.AddKeyEvent(ImGuiKey_Backspace, down);
                continue;
            }
            const ImGuiKey key = androidEditorImGuiKey(keyEvent->keyCode, keyEvent->scanCode);
            if (key == ImGuiKey_None) continue;
            io.AddKeyEvent(key, down);
            // a hardware keyboard's characters arrive on the key event; with the soft
            // keyboard up the same characters arrive through the text input state instead
            if (down && !state.softKeyboardShown && keyEvent->unicodeChar >= 32 &&
                    keyEvent->unicodeChar != 127) {
                io.AddInputCharacter(keyEvent->unicodeChar);
            }
        }
        android_app_clear_key_events(inputBuffer);
    }

    if (inputBuffer->motionEventsCount != 0) {
        for (uint64_t i = 0; i < inputBuffer->motionEventsCount; ++i) {
            GameActivityMotionEvent* motionEvent = &inputBuffer->motionEvents[i];
            if ((motionEvent->source & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK) {
                continue;
            }
            const int pointerAction = motionEvent->action & AMOTION_EVENT_ACTION_MASK;
            if (motionEvent->pointerCount <= 0) continue;

            if (pointerAction == AMOTION_EVENT_ACTION_SCROLL) {
                const float hscroll = GameActivityPointerAxes_getAxisValue(&motionEvent->pointers[0], AMOTION_EVENT_AXIS_HSCROLL);
                const float vscroll = GameActivityPointerAxes_getAxisValue(&motionEvent->pointers[0], AMOTION_EVENT_AXIS_VSCROLL);
                if (hscroll != 0.0f || vscroll != 0.0f)
                    io.AddMouseWheelEvent(hscroll, vscroll);
                continue;
            }

            const int actionIndex = (motionEvent->action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >>
                AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
            const int eventPointer = actionIndex < static_cast<int>(motionEvent->pointerCount) ? actionIndex : 0;
            state.penPressureValue = androidEditorPointerPressure(motionEvent->pointers[eventPointer]);

            // two touch pointers: pinch zooms and a two-finger drag pans through
            // PointerGestures (the canvases' trackpad model); the mouse feed below
            // pauses while they are down so neither gesture drags objects
            const bool touchPointer = GameActivityPointerAxes_getToolType(&motionEvent->pointers[eventPointer]) != AMOTION_EVENT_TOOL_TYPE_MOUSE;
            if (touchPointer) {
                if (pointerAction == AMOTION_EVENT_ACTION_DOWN || pointerAction == AMOTION_EVENT_ACTION_POINTER_DOWN) {
                    const GameActivityPointerAxes& p = motionEvent->pointers[eventPointer];
                    state.touchPointers[p.id] = ImVec2(GameActivityPointerAxes_getX(&p), GameActivityPointerAxes_getY(&p));
                } else if (pointerAction == AMOTION_EVENT_ACTION_MOVE) {
                    for (int pi = 0; pi < static_cast<int>(motionEvent->pointerCount); ++pi) {
                        const GameActivityPointerAxes& p = motionEvent->pointers[pi];
                        state.touchPointers[p.id] = ImVec2(GameActivityPointerAxes_getX(&p), GameActivityPointerAxes_getY(&p));
                    }
                } else if (pointerAction == AMOTION_EVENT_ACTION_UP || pointerAction == AMOTION_EVENT_ACTION_POINTER_UP) {
                    state.touchPointers.erase(motionEvent->pointers[eventPointer].id);
                } else if (pointerAction == AMOTION_EVENT_ACTION_CANCEL) {
                    state.touchPointers.clear();
                }
                if (state.touchPointers.size() >= 2) {
                    auto first = state.touchPointers.begin();
                    const ImVec2 a = first->second;
                    ++first;
                    const ImVec2 b = first->second;
                    const float dx = a.x - b.x, dy = a.y - b.y;
                    const float distance = std::sqrt(dx * dx + dy * dy);
                    const float midX = (a.x + b.x) * 0.5f, midY = (a.y + b.y) * 0.5f;
                    if (state.pinching && state.pinchDistance > 0.0f && distance > 0.0f) {
                        PointerGestures::addMagnify(distance / state.pinchDistance - 1.0f);
                        PointerGestures::addPreciseScroll(midX - state.pinchMidX, midY - state.pinchMidY,
                                                          ScrollPhase::Unphased, false, androidEditorMonotonicSeconds());
                    }
                    state.pinching = true;
                    state.pinchDistance = distance;
                    state.pinchMidX = midX;
                    state.pinchMidY = midY;
                } else {
                    state.pinching = false;
                }

                // one-finger drag-to-scroll (scrollable windows, the hub first):
                // past a small threshold the press is released and the drag feeds
                // wheel deltas below, so pages scroll under a finger on a phone
                if (state.touchPointers.size() == 1) {
                    const ImVec2& pos = state.touchPointers.begin()->second;
                    if (pointerAction == AMOTION_EVENT_ACTION_DOWN) {
                        state.dragScrolling = false;
                        state.dragStartX = pos.x;
                        state.dragStartY = pos.y;
                        state.dragLastX = pos.x;
                        state.dragLastY = pos.y;
                        state.dragScrollDeltaY = 0.0f;
                    } else if (pointerAction == AMOTION_EVENT_ACTION_MOVE) {
                        const float dy = pos.y - state.dragLastY;
                        state.dragLastX = pos.x;
                        state.dragLastY = pos.y;
                        if (!state.dragScrolling) {
                            const float dxTotal = pos.x - state.dragStartX;
                            const float dyTotal = pos.y - state.dragStartY;
                            if (dxTotal * dxTotal + dyTotal * dyTotal > 28.0f * 28.0f && androidEditorDragScrollEligible()) {
                                state.dragScrolling = true;
                                state.dragScrollDeltaY = 0.0f;
                                io.AddMouseButtonEvent(0, false);
                            }
                        }
                        if (state.dragScrolling) state.dragScrollDeltaY += dy;
                    }
                }
                if (pointerAction == AMOTION_EVENT_ACTION_UP || pointerAction == AMOTION_EVENT_ACTION_CANCEL)
                    state.dragScrolling = false;
            }

            if (pointerAction == AMOTION_EVENT_ACTION_HOVER_MOVE ||
                    pointerAction == AMOTION_EVENT_ACTION_HOVER_ENTER ||
                    pointerAction == AMOTION_EVENT_ACTION_HOVER_EXIT) {
                if ((motionEvent->source & AINPUT_SOURCE_MOUSE) == AINPUT_SOURCE_MOUSE) {
                    if (pointerAction == AMOTION_EVENT_ACTION_HOVER_EXIT) {
                        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                    } else {
                        io.AddMousePosEvent(GameActivityPointerAxes_getX(&motionEvent->pointers[0]),
                                            GameActivityPointerAxes_getY(&motionEvent->pointers[0]));
                    }
                }
                continue;
            }

            // one pointer feeds ImGui's mouse; two are the pinch/pan gesture above
            const GameActivityPointerAxes& pointer = motionEvent->pointers[eventPointer];
            const bool isMouse = GameActivityPointerAxes_getToolType(&pointer) == AMOTION_EVENT_TOOL_TYPE_MOUSE;
            const float x = GameActivityPointerAxes_getX(&pointer);
            const float y = GameActivityPointerAxes_getY(&pointer);

            if (state.pinching) {
                // the gesture owns the pointers this event
            } else if (pointerAction == AMOTION_EVENT_ACTION_DOWN || pointerAction == AMOTION_EVENT_ACTION_POINTER_DOWN) {
                if (eventPointer == 0 || isMouse) {
                    io.AddMousePosEvent(x, y);
                    if (isMouse) {
                        if (motionEvent->buttonState & AMOTION_EVENT_BUTTON_PRIMARY)
                            io.AddMouseButtonEvent(0, true);
                        if (motionEvent->buttonState & AMOTION_EVENT_BUTTON_SECONDARY)
                            io.AddMouseButtonEvent(1, true);
                        if (motionEvent->buttonState & AMOTION_EVENT_BUTTON_TERTIARY)
                            io.AddMouseButtonEvent(2, true);
                    } else if (eventPointer == 0) {
                        io.AddMouseButtonEvent(0, true);
                    }
                }
            } else if (pointerAction == AMOTION_EVENT_ACTION_MOVE) {
                // MOVE carries every pointer; the editor's mouse follows the first one
                io.AddMousePosEvent(GameActivityPointerAxes_getX(&motionEvent->pointers[0]),
                                    GameActivityPointerAxes_getY(&motionEvent->pointers[0]));
                if (isMouse) {
                    io.AddMouseButtonEvent(0, (motionEvent->buttonState & AMOTION_EVENT_BUTTON_PRIMARY) != 0);
                    io.AddMouseButtonEvent(1, (motionEvent->buttonState & AMOTION_EVENT_BUTTON_SECONDARY) != 0);
                    io.AddMouseButtonEvent(2, (motionEvent->buttonState & AMOTION_EVENT_BUTTON_TERTIARY) != 0);
                }
            } else if (pointerAction == AMOTION_EVENT_ACTION_UP || pointerAction == AMOTION_EVENT_ACTION_POINTER_UP) {
                io.AddMousePosEvent(x, y);
                if (isMouse) {
                    io.AddMouseButtonEvent(0, false);
                    io.AddMouseButtonEvent(1, false);
                    io.AddMouseButtonEvent(2, false);
                } else if (eventPointer == 0 && pointerAction == AMOTION_EVENT_ACTION_UP) {
                    io.AddMouseButtonEvent(0, false);
                }
            } else if (pointerAction == AMOTION_EVENT_ACTION_CANCEL) {
                io.AddMouseButtonEvent(0, false);
                io.AddMouseButtonEvent(1, false);
                io.AddMouseButtonEvent(2, false);
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            }
        }
        if (state.dragScrolling && state.dragScrollDeltaY != 0.0f) {
            io.AddMouseWheelEvent(0.0f, state.dragScrollDeltaY / 48.0f);
            state.dragScrollDeltaY = 0.0f;
        }
        android_app_clear_motion_events(inputBuffer);
    }
}

// The EditorFrame platform hook (between the GL new frame and ImGui::NewFrame): the
// display size and delta like the Linux backend's, then this frame's input.
void androidEditorNewFramePlatform() {
    AndroidEditorState& state = *gAndroidEditor;
    ImGuiIO& io = ImGui::GetIO();
    // the effective UI scale follows the window size (a rotation changes the
    // design width it targets); App re-applies DPI scale and rescales the
    // restored layout when the monitor's scale changes, as on a desktop
    // window moving between monitors
    {
        const float effective = androidEditorEffectiveScale(state);
        if (std::fabs(effective - state.dpiScale) > 0.01f) {
            state.dpiScale = effective;
            androidEditorUpdateMonitors();
        }
    }
    if (state.hasWindow && state.app->window) {
        ImGui_ImplAndroid_NewFrame();
    } else {
        const ImVec2 size = androidEditorCurrentWindowSize();
        io.DisplaySize = size;
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        const double current = androidEditorMonotonicSeconds();
        io.DeltaTime = state.frameTime > 0.0 ? static_cast<float>(current - state.frameTime) : 1.0f / 60.0f;
        state.frameTime = current;
    }

    // the touch cursor follows its setting every frame (a captured Play session
    // keeps the hidden cursor its mouse mode asked for)
    if (!(state.gameMouseMode == MouseMode::CAPTURED && !state.mouseControlSuspended))
        io.MouseDrawCursor = AppSettings::getTouchCursorVisible();

    androidEditorPollInput(state);

    if (state.app->textInputState) {
        state.app->textInputState = 0;
        androidEditorApplyTextInputState(state);
    }
    if (gAndroidEditorActionPending.exchange(false)) {
        io.AddKeyEvent(ImGuiKey_Enter, true);
        io.AddKeyEvent(ImGuiKey_Enter, false);
    }

    // the soft keyboard follows ImGui's text fields (the imgui android example's rule):
    // shown on the rising edge of WantTextInput, hidden on the falling one; a keyboard
    // the user dismissed with Back stays dismissed while the field keeps focus
    const bool wantTextInput = io.WantTextInput;
    if (wantTextInput != state.wantTextInputLast) {
        state.wantTextInputLast = wantTextInput;
        androidEditorShowSoftKeyboard(state, wantTextInput);
    }
    // a keyboard the user hid (Back) over a still-focused field stays hidden: only a
    // fresh rising edge shows it again
}

void androidEditorPollEvents(AndroidEditorState& state, double timeoutSeconds) {
    const int timeoutMs = timeoutSeconds < 0.0 ? -1 : static_cast<int>(timeoutSeconds * 1000.0);
    int events = 0;
    android_poll_source* source = nullptr;
    if (ALooper_pollOnce(timeoutMs, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0 && source != nullptr) {
        source->process(state.app, source);
    }
}

void androidEditorHandleAppCmd(android_app* app, int32_t cmd) {
    AndroidEditorState& state = *gAndroidEditor;
    (void)app;
    switch (cmd) {
        case APP_CMD_INIT_WINDOW:
            if (state.app->window != nullptr) {
                ANativeWindow_acquire(state.app->window);
                state.hasWindow = true;
                const ImVec2 size = ImVec2(
                    static_cast<float>(ANativeWindow_getWidth(state.app->window)),
                    static_cast<float>(ANativeWindow_getHeight(state.app->window)));
                state.windowWidth = static_cast<int>(size.x);
                state.windowHeight = static_cast<int>(size.y);
                if (state.display != EGL_NO_DISPLAY && state.context != EGL_NO_CONTEXT) {
                    if (androidEditorCreateSurface(state))
                        androidEditorMakeCurrent(state);
                }
                // a recreated window is a new ANativeWindow: point the ImGui Android
                // backend at it (its NewFrame reads the size from the stored pointer)
                if (ImGui::GetCurrentContext() != nullptr)
                    ImGui_ImplAndroid_Init(state.app->window);
            }
            break;
        case APP_CMD_TERM_WINDOW:
            androidEditorDestroySurface(state);
            if (state.hasWindow && state.app->window != nullptr)
                ANativeWindow_release(state.app->window);
            state.hasWindow = false;
            break;
        case APP_CMD_GAINED_FOCUS:
            state.focused = true;
            break;
        case APP_CMD_LOST_FOCUS:
            state.focused = false;
            break;
        case APP_CMD_START:
            state.visible = true;
            break;
        case APP_CMD_STOP:
            state.visible = false;
            break;
        case APP_CMD_PAUSE:
            state.visible = false;
            break;
        case APP_CMD_RESUME:
            state.visible = true;
            break;
        case APP_CMD_EDITOR_ACTION:
            gAndroidEditorActionPending = true;
            break;
        case APP_CMD_LOW_MEMORY:
            // the context and its GL objects stay (the surface may return); the engine
            // releases what it can through its own low-memory path
            BLAFT_LOG("low memory (editor keeps its context)");
            break;
        default:
            break;
    }
}

void androidEditorHandleCmdProxy(android_app* app, int32_t cmd) {
    androidEditorHandleAppCmd(app, cmd);
}

bool androidEditorAllMotionFilter(const GameActivityMotionEvent*) {
    return true;
}

bool androidEditorKeyFilter(const GameActivityKeyEvent* event) {
    if (event->keyCode == AKEYCODE_BACK)
        return (event->flags & AKEY_EVENT_FLAG_SOFT_KEYBOARD) != 0;
    if ((event->source & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD ||
            (event->source & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK) {
        return false;
    }
    return androidEditorImGuiKey(event->keyCode, event->scanCode) != ImGuiKey_None;
}

// A second android_main in this process (a recreated activity while the editor runs):
// acknowledge the glue's commands and drop its input, so this thread never blocks the
// UI thread and nothing is drawn twice. The editor process exits when its session
// ends, so in practice this only covers the activity-recreation gap.
void androidEditorRunWithoutSession(android_app* app) {
    app->onAppCmd = nullptr;
    while (!app->destroyRequested) {
        int events = 0;
        android_poll_source* source = nullptr;
        if (ALooper_pollOnce(100, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0 && source != nullptr) {
            source->process(app, source);
        }
        android_input_buffer* input = android_app_swap_input_buffers(app);
        if (input != nullptr) {
            android_app_clear_motion_events(input);
            android_app_clear_key_events(input);
        }
        app->textInputState = 0;
    }
}

} // namespace

editor::App editor::Backend::app;

int editor::Backend::init(int argc, char** argv) {
    AndroidEditorState& state = *gAndroidEditor;
    setEditorHost(&app);
    app.initializeSettings();

    state.densityScale = androidEditorUiScale();
    state.dpiScale = state.densityScale;

    state.app->motionEventFilter = androidEditorAllMotionFilter;
    state.app->keyEventFilter = androidEditorKeyFilter;

    // the first window: the EGL surface and every GL call wait for it
    while (!state.hasWindow && !state.app->destroyRequested && !state.shouldClose) {
        androidEditorPollEvents(state, -1.0);
    }
    if (!state.hasWindow) {
        return 0;
    }
    state.dpiScale = androidEditorEffectiveScale(state);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    androidEditorInitImGuiPlatform();

    app.setup();
    androidEditorPollEvents(state, 0.0);
    state.renderer = std::make_unique<editor::Renderer>();
    {
        const ImVec2 size = androidEditorCurrentWindowSize();
        if (!state.renderer->init(androidEditorRendererPlatform(),
                                  static_cast<int>(size.x), static_cast<int>(size.y), true)) {
            androidEditorShutdownImGuiPlatform();
            ImGui::DestroyContext();
            state.renderer.reset();
            return -1;
        }
    }

    state.editorFrame.init(*state.renderer, app, androidEditorNewFramePlatform);

    auto renderFrame = [&](bool forceRedraw) {
        if (state.shouldClose) return;
        editor::EditorFrameState frameState{state.redrawRequested};
        frameState.framePeriod = 1.0 / 60.0;
        frameState.forceRedraw = forceRedraw;
        frameState.minimized = !state.hasWindow;
        frameState.focused = state.focused && state.hasWindow;
        const ImVec2 size = androidEditorCurrentWindowSize();
        frameState.width = static_cast<int>(size.x);
        frameState.height = static_cast<int>(size.y);
        state.windowWidth = frameState.width;
        state.windowHeight = frameState.height;
        if (!state.editorFrame.run(frameState))
            state.shouldClose = true;
    };

    app.setLoadingPump([&](bool render) {
        androidEditorPollEvents(state, 0.0);
        if (render && !state.shouldClose && !state.app->destroyRequested)
            renderFrame(true);
    });

    bool engineStarted = false;
    if (!state.shouldClose && !state.app->destroyRequested) {
        app.engineInit(argc, argv);
        engineStarted = true;
    }
    bool engineViewReady = false;
    if (engineStarted && !state.shouldClose && !state.app->destroyRequested) {
        app.engineViewLoaded();
        engineViewReady = true;
    }
    if (engineStarted && !state.shouldClose && !state.app->destroyRequested)
        app.loadStartupProject();

    // no wake callback: the loop polls with at most app.idleWaitSeconds(0.1), so a
    // worker thread's wake lands within that bound (ALooper_wake needs API 28+)

    constexpr double IDLE_WAIT_TIMEOUT = 0.1;
    while (!state.shouldClose && !state.app->destroyRequested) {
        androidEditorPollEvents(state, state.editorFrame.isIdle() ? app.idleWaitSeconds(IDLE_WAIT_TIMEOUT) : 0.0);
        if (state.shouldClose || state.app->destroyRequested) break;
        // a rotation flips the aspect the saved dock sizes were built for: in the
        // other orientation they squeeze the scene out (an inspector saved at 22%
        // of a landscape width is half a portrait one). Rebuild the default layout
        // at the new size between frames; open tabs and panel states ride along.
        {
            const ImVec2 size = androidEditorCurrentWindowSize();
            if (size.x > 0.0f && size.y > 0.0f) {
                const bool portraitNow = size.y > size.x;
                if (!state.portraitKnown) {
                    state.portraitKnown = true;
                    state.portrait = portraitNow;
                } else if (portraitNow != state.portrait) {
                    state.portrait = portraitNow;
                    // not while the hub covers the editor or a project is still
                    // loading: a layout switch mid-load is how a creation flow
                    // can be thrown out of its scene
                    if (!app.isProjectHubOpen() && !app.isProjectLoading())
                        app.resetLayout();
                }
            }
        }
        app.beforeFrame();
        if (state.shouldClose || state.app->destroyRequested) break;
        renderFrame(false);
        if (app.consumeBenchmarkExit())
            state.shouldClose = true;
    }

    app.shutdownBackgroundWork();
    {
        const ImVec2 size = androidEditorCurrentWindowSize();
        app.saveWindowSettings(static_cast<int>(size.x), static_cast<int>(size.y), false, state.dpiScale);
    }

    state.renderer->shutdownImGui();
    androidEditorShutdownImGuiPlatform();
    ImGui::DestroyContext();
    if (engineViewReady)
        app.engineViewDestroyed();
    state.renderer.reset();
    if (engineStarted)
        app.engineShutdown();
    return app.getExitCode();
}

editor::App& editor::Backend::getApp() {
    return app;
}

void editor::Backend::disableMouseCursor() {
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.MouseDrawCursor = false;
    // no OS cursor to capture or hide on a touch host: pointer capture in Play is
    // relative motion the touch/mouse path does not synthesize (see setMouseMode)
}

void editor::Backend::enableMouseCursor() {
    ImGuiIO& io = ImGui::GetIO();
    // the software cursor is the touch host's setting (hidden by default): the
    // Scene view asks for the editor cursor every frame, and this is where that
    // request meets the user's toggle instead of drawing an arrow under the finger
    io.MouseDrawCursor = AppSettings::getTouchCursorVisible();
}

void editor::Backend::setMouseControlSuspended(bool suspended) {
    AndroidEditorState& state = *gAndroidEditor;
    if (state.mouseControlSuspended == suspended) return;
    state.mouseControlSuspended = suspended;
    if (suspended)
        enableMouseCursor();
    else
        setMouseMode(state.gameMouseMode);
}

void editor::Backend::setMouseMode(MouseMode mode) {
    AndroidEditorState& state = *gAndroidEditor;
    state.gameMouseMode = mode;
    if (state.mouseControlSuspended) return;
    // CAPTURED/CONFINED/HIDDEN have no Android equivalent in this host: the pointer
    // stays where the touch or mouse puts it, and the software cursor follows
    // disable/enableMouseCursor above. A relative-motion capture is a Play-mode
    // feature of the mobile layout pass, not something to fake here.
    switch (mode) {
        case MouseMode::CAPTURED: disableMouseCursor(); break;
        case MouseMode::CONFINED: enableMouseCursor(); break;
        case MouseMode::HIDDEN: disableMouseCursor(); break;
        case MouseMode::NORMAL: enableMouseCursor(); break;
    }
}

void editor::Backend::setGameCursorInSceneRect(bool inSceneRect) {
    gAndroidEditor->gameCursorInSceneRect = inSceneRect;
}

void editor::Backend::closeWindow() {
    if (gAndroidEditor)
        gAndroidEditor->shouldClose = true;
}

float editor::Backend::penPressure() {
    return gAndroidEditor ? gAndroidEditor->penPressureValue : -1.0f;
}

bool editor::Backend::supportsViewports() {
    return false;
}

bool editor::Backend::isTouchHost() {
    return true;
}

bool editor::Backend::isRunningOnWayland() {
    return false;
}

ImVec2 editor::Backend::sceneRenderScale(ImVec2 framebufferScale, float dpiScale) {
    if (framebufferScale.x <= 0.0f) framebufferScale.x = 1.0f;
    if (framebufferScale.y <= 0.0f) framebufferScale.y = 1.0f;
    // No supersampling past the framebuffer scale on a phone: DisplaySize already
    // is the physical pixel size (a ~400 ppi panel), so raising the scene to the
    // density scale (2.75x, over 7x the fragments) bought invisible sharpness at
    // single-digit frame rates in the Scene/Game views. dpiScale stays unused.
    (void)dpiScale;
    return framebufferScale;
}

float editor::Backend::setMainMenu(const PlatformMenuModel& model, PlatformMenuCallback callback) {
    // App draws the menu bar with ImGui (no native menu on Android)
    (void)model;
    (void)callback;
    return 0.0f;
}

bool editor::Backend::nativeMenuHandlesKeyEquivalents() {
    return false;
}

ImTextureID editor::Backend::getImGuiTexture(TextureRender* texture) {
    if (!texture || !texture->isCreated() || !gAndroidEditor || !gAndroidEditor->renderer)
        return ImTextureID{};
    return gAndroidEditor->renderer->getTexture(texture);
}

void editor::Backend::updateWindowTitle(const std::string& projectName) {
    // Android shows the activity label, not a window title; the editor's own title
    // bars carry the project name
    (void)projectName;
}

void* editor::Backend::getNFDWindowHandle() {
    // no NFD on Android (and no desktop window handle to give it)
    return nullptr;
}

extern "C" JNIEXPORT void JNICALL
Java_com_blaftergin_editor_MainActivity_onBackPressedNative(JNIEnv*, jobject) {
    gAndroidEditorBackPressed = true;
}

// The GameActivity entry point (the manifest's lib_name): one editor session per
// process, in the player's AndroidMain pattern but for the editor host.
extern "C" void android_main(android_app* app) {
    if (gAndroidEditorSessionRunning.exchange(true)) {
        BLAFT_LOG("editor session already running in this process; this activity stays idle");
        androidEditorRunWithoutSession(app);
        gAndroidEditorSessionRunning = false;
        return;
    }

    AndroidEditorState state;
    state.app = app;
    state.internalDataPath = app->activity->internalDataPath ? app->activity->internalDataPath : "";
    gAndroidEditor = &state;

    app->userData = &state;
    app->onAppCmd = androidEditorHandleCmdProxy;

    // the glue's thread is not JNI-attached: attach once for the session (the process
    // exits when the session ends, so nothing detaches it)
    {
        JavaVM* vm = app->activity->vm;
        JNIEnv* env = nullptr;
        if (vm && vm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
            state.env = env;
            androidhost::setup(env, app->activity->javaGameActivity);
            // the microphone backend's permission JNI (the player's own setup)
            jasperengine::microphoneAndroidSetup(env, app->activity->javaGameActivity);
        } else {
            BLAFT_LOG_ERROR("could not attach the editor thread to JNI");
        }
    }

    namespace fs = std::filesystem;
    std::error_code ec;
    if (!state.internalDataPath.empty()) {
        fs::create_directories(state.internalDataPath, ec);
        fs::create_directories(fs::path(state.internalDataPath) / "tmp", ec);
        fs::create_directories(fs::path(state.internalDataPath) / "editor", ec);
        // settings.yaml, the layout ini, editor.log, the Project Hub's projects and
        // every other editor path resolve under the writable internal data path,
        // exactly as a desktop launch from its own working directory resolves them
        setenv("HOME", state.internalDataPath.c_str(), 1);
        setenv("TMPDIR", (state.internalDataPath + "/tmp").c_str(), 1);
        setenv("JASPERENGINE_EDITOR_DIR", (state.internalDataPath + "/editor").c_str(), 1);
        if (chdir(state.internalDataPath.c_str()) != 0)
            BLAFT_LOG_ERROR("chdir to the internal data path failed");
    }

    // the editor's own start (editor/main.cpp's runEditor, minus its CLI subcommands,
    // which have no meaning in an APK): logging, then the launch flags from the
    // debug.blaftergin.args system property (the emulator test's --project/--hub)
    editor::Out::startLogging();
    editor::titlefonts::installWebFontDecoder();
    editor::tilemap::installTileOpacityProvider();

    std::vector<std::string> launchArgsStorage;
    {
        char property[PROP_VALUE_MAX] = {};
        if (__system_property_get("debug.blaftergin.args", property) > 0) {
            std::istringstream words(property);
            for (std::string word; words >> word;) launchArgsStorage.push_back(word);
        }
    }
    for (size_t i = 0; i < launchArgsStorage.size(); ++i) {
        if (launchArgsStorage[i] == "--hub") {
            editor::hub::launchOptions().forceHub = true;
        } else if (launchArgsStorage[i] == "--project" && i + 1 < launchArgsStorage.size()) {
            editor::hub::launchOptions().project = launchArgsStorage[++i];
        }
    }

    std::vector<char*> launchArgv;
    launchArgv.push_back(const_cast<char*>("blaftergin-editor"));
    for (std::string& arg : launchArgsStorage)
        launchArgv.push_back(arg.data());
    launchArgv.push_back(nullptr);

    const int result = editor::Backend::init(static_cast<int>(launchArgv.size()) - 1, launchArgv.data());
    editor::Out::stopLogging();
    BLAFT_LOG("editor session ended with code %d", result);
    // the static App cannot run a second session in this process (see the file
    // header): exit like the player's End Process On Quit, without static destructors
    _exit(result);
}
