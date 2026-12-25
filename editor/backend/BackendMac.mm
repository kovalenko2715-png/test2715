// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AppSettings.h"
#include "diag/HangWatchdog.h"
#include "Backend.h"
#include "EditorHost.h"

#include "JasperEngineGameController.h"
#include "Engine.h"
#include "Input.h"
#include "window/PlayInput.h"
#include "Platform.h"
#include "util/FrameLimiter.h"
#include "util/DoubleClicks.h"
#include "util/PointerGestures.h"
#include "WindowMac.h"
#include "profiler/FrameTimes.h"
#include "profiler/Profile.h"
#include "render/SystemRender.h"
#include "shader/ShaderWarmup.h"

#include "imgui_impl_metal.h"
#include "imgui_impl_osx.h"

#include "nfd.hpp"

#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <MetalKit/MetalKit.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace jasperengine;
using jasperengine::editor::PlatformMenuCallback;
using jasperengine::editor::PlatformMenuCommand;
using jasperengine::editor::PlatformMenuItem;
using jasperengine::editor::PlatformMenuItemType;
using jasperengine::editor::PlatformMenuRole;
using jasperengine::editor::PlatformMenuModel;

@class JasperEngineEditorApplicationDelegate;
@class JasperEngineEditorMenuTarget;
@class JasperEngineEditorMetalView;
@class JasperEngineEditorWindowDelegate;

namespace {

constexpr double IDLE_ENTER_DELAY = 0.5;
constexpr double IDLE_WAIT_TIMEOUT = 0.1;

struct NativeMenu {
    PlatformMenuModel model;
    std::unordered_map<NSInteger, PlatformMenuCommand> commands;
    std::vector<PlatformMenuCommand> pendingCommands;
    NSInteger nextCommand = 1;
};

struct MacBackendData {
    __strong NSWindow* window = nil;
    __strong MTKView* view = nil;
    __strong JasperEngineEditorApplicationDelegate* applicationDelegate = nil;
    __strong JasperEngineEditorWindowDelegate* windowDelegate = nil;
    __strong JasperEngineEditorMenuTarget* menuTarget = nil;
    __strong id eventMonitor = nil;

    __strong id<MTLDevice> device = nil;
    __strong id<MTLCommandQueue> commandQueue = nil;
    __strong MTLRenderPassDescriptor* frameDescriptor = nil;
    __strong id<MTLTexture> frameColorTexture = nil;
    __strong id<CAMetalDrawable> frameDrawable = nil;
    __strong NSTimer* liveResizeTimer = nil;

    NativeMenu menu;
    bool shouldClose = false;
    bool redrawRequested = true;
    bool applicationActive = true;
    bool mouseControlSuspended = false;
    bool gameCursorInSceneRect = false;
    bool gameCursorHidden = false;
    bool renderingReady = false;
    bool frameInProgress = false;
    bool liveResizeActive = false;
    MouseMode gameMouseMode = MouseMode::NORMAL;
    double virtualMouseX = 0.0;
    double virtualMouseY = 0.0;
    double rawMouseX = 0.0;
    double rawMouseY = 0.0;
    double framePeriod = 1.0 / 60.0;
};

MacBackendData* backend = nullptr;
nfdwindowhandle_t nativeWindowHandle{};

double monotonicSeconds() {
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(
        Clock::now().time_since_epoch()).count();
}

#if defined(JASPERENGINE_NATIVE_MENU)

NSString* stringFromUtf8(const std::string& text) {
    NSString* result = [[NSString alloc]
        initWithBytes:text.data()
               length:text.size()
             encoding:NSUTF8StringEncoding];
    return result ?: @"";
}

#endif

void requestRedraw() {
    if (backend) backend->redrawRequested = true;
}

void postWakeEvent() {
    if (!backend) return;
    @autoreleasepool {
        NSEvent* event = [NSEvent
            otherEventWithType:NSEventTypeApplicationDefined
                       location:NSZeroPoint
                  modifierFlags:0
                      timestamp:0
                   windowNumber:0
                        context:nil
                        subtype:0
                          data1:0
                          data2:0];
        [NSApp postEvent:event atStart:NO];
    }
}

void updateFramePeriod() {
    if (!backend || !backend->window) return;
    NSScreen* screen = backend->window.screen ?: NSScreen.mainScreen;
    NSInteger refreshRate = 60;
    if (@available(macOS 12.0, *))
        refreshRate = std::max<NSInteger>(screen.maximumFramesPerSecond, 1);
    backend->framePeriod = 1.0 / static_cast<double>(refreshRate);
}

bool syncDrawableSize() {
    if (!backend || !backend->view || !backend->window) return false;

    const NSSize backingSize = [backend->view
        convertSizeToBacking:backend->view.bounds.size];
    const CGSize desiredSize = CGSizeMake(
        std::max<CGFloat>(std::round(backingSize.width), 1.0),
        std::max<CGFloat>(std::round(backingSize.height), 1.0));
    CAMetalLayer* layer = static_cast<CAMetalLayer*>(backend->view.layer);
    const CGSize currentSize = layer.drawableSize;
    const bool changed = currentSize.width != desiredSize.width ||
        currentSize.height != desiredSize.height;

    layer.contentsScale = backend->window.backingScaleFactor;
    if (changed) layer.drawableSize = desiredSize;
    return changed;
}

// Cocoa works in points and the framebuffer scale already carries Retina
// density, so a DPI scale above 1 would scale fonts and sizes a second time.
void normalizeMonitorDpiScale() {
    for (ImGuiPlatformMonitor& monitor : ImGui::GetPlatformIO().Monitors)
        monitor.DpiScale = 1.0f;
}

float getWindowDpiScale(ImGuiViewport*) {
    return 1.0f;
}

// imgui_impl_metal sizes a detached window's drawable from viewport->DpiScale,
// which is the UI scale above. The backing store still scales with the screen.
void setViewportDrawableSize(ImGuiViewport* viewport, ImVec2 size) {
    void* handle = viewport->PlatformHandleRaw ? viewport->PlatformHandleRaw
                                               : viewport->PlatformHandle;
    if (!handle) return;
    NSWindow* window = (__bridge NSWindow*)handle;
    CAMetalLayer* layer = static_cast<CAMetalLayer*>(window.contentView.layer);
    if (!layer) return;

    const CGFloat scale = window.backingScaleFactor;
    layer.drawableSize = CGSizeMake(
        std::max<CGFloat>(std::round(size.x * scale), 1.0),
        std::max<CGFloat>(std::round(size.y * scale), 1.0));
}

void releaseCapturedCursor(bool restorePosition) {
    if (!backend || !WindowMac::isCursorCaptured()) return;
    WindowMac::setCursorCaptured(false, restorePosition);
    backend->rawMouseX = backend->rawMouseY = 0.0;
}

void showEditorCursor() {
    if (!backend) return;
    releaseCapturedCursor(true);
    if (ImGui::GetCurrentContext()) {
        ImGuiIO& io = ImGui::GetIO();
        io.MouseDrawCursor = false;
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    }
    WindowMac::setCursorHidden(false);
    backend->gameCursorHidden = false;
}

void hideEditorCursor() {
    if (!backend) return;
    releaseCapturedCursor(true);
    ImGuiIO& io = ImGui::GetIO();
    io.MouseDrawCursor = false;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    WindowMac::setCursorHidden(true);
    backend->gameCursorHidden = true;
}

void confineEditorCursor() {
    if (!backend) return;
    releaseCapturedCursor(true);
    ImGuiIO& io = ImGui::GetIO();
    io.MouseDrawCursor = false;
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    WindowMac::setCursorHidden(false);
    backend->gameCursorHidden = false;
}

void applyHoverVisibility(bool force = false) {
    if (!backend || backend->mouseControlSuspended ||
        backend->gameMouseMode != MouseMode::HIDDEN)
        return;
    const bool shouldHide = backend->gameCursorInSceneRect;
    if (!force && shouldHide == backend->gameCursorHidden) return;
    if (shouldHide) hideEditorCursor();
    else showEditorCursor();
}

void captureEditorCursor() {
    if (!backend || WindowMac::isCursorCaptured() || !backend->applicationActive)
        return;
    ImGuiIO& io = ImGui::GetIO();
    io.MouseDrawCursor = false;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    // ImGui parks MousePos at -FLT_MAX while the cursor is outside the window
    backend->virtualMouseX = io.MousePos.x > -FLT_MAX
        ? io.MousePos.x : backend->view.bounds.size.width * 0.5;
    backend->virtualMouseY = io.MousePos.y > -FLT_MAX
        ? io.MousePos.y : backend->view.bounds.size.height * 0.5;
    backend->rawMouseX = backend->rawMouseY = 0.0;
    WindowMac::setCursorCaptured(true, true);
    WindowMac::setCursorHidden(true);
    backend->gameCursorHidden = true;
}

void applyRelativeMouseData() {
    if (!backend || !WindowMac::isCursorCaptured() || !backend->applicationActive) {
        if (backend) backend->rawMouseX = backend->rawMouseY = 0.0;
        return;
    }
    backend->virtualMouseX += backend->rawMouseX;
    // A move event's deltaY comes from the CGEvent delta, which points down
    // like ImGui's coordinates (unlike scrollingDeltaY).
    backend->virtualMouseY += backend->rawMouseY;
    backend->rawMouseX = backend->rawMouseY = 0.0;

    // imgui_impl_osx posts an absolute position per move event, frozen at the
    // lock point while captured. WantSetMousePos drops those queued positions
    // so they can't race ours; the OSX backend never acts on the flag.
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = ImVec2(static_cast<float>(backend->virtualMouseX),
                         static_cast<float>(backend->virtualMouseY));
    io.WantSetMousePos = true;
}

void confinePointerToWindow() {
    if (!backend || !backend->applicationActive ||
        backend->gameMouseMode != MouseMode::CONFINED ||
        backend->mouseControlSuspended)
        return;
    WindowMac::confinePointerToWindow();
}

// Backend::penPressure: outside MacBackendData, which exists only between init and shutdown
float nativePenPressure = -1.0f;

// A mouse or tablet event's pen pressure: a tablet's point (also a mouse event's subtype), 0 for a
// pen coming into proximity, -1 for a mouse, a puck or a pen leaving (MacInputRouter's
// macPenPressure is the players')
float eventPenPressure(NSEvent* event) {
    // subtype throws on the events that have none: only mouse events reach it
    const bool proximity = event.type == NSEventTypeTabletProximity ||
        (event.type != NSEventTypeTabletPoint && event.subtype == NSEventSubtypeTabletProximity);
    if (proximity) {
        const bool pen = event.pointingDeviceType == NSPointingDeviceTypePen ||
                         event.pointingDeviceType == NSPointingDeviceTypeEraser;
        return event.isEnteringProximity && pen ? 0.0f : -1.0f;
    }
    if (event.type == NSEventTypeTabletPoint || event.subtype == NSEventSubtypeTabletPoint)
        return std::clamp(static_cast<float>(event.pressure), 0.0f, 1.0f);
    return -1.0f;
}

void updatePenPressure(NSEvent* event) {
    nativePenPressure = eventPenPressure(event);
    // a game in Play reads it too
    Input::setPenPressure(nativePenPressure);
}

editor::ScrollPhase scrollPhase(NSEventPhase phase) {
    if (phase & NSEventPhaseMayBegin) return editor::ScrollPhase::MayBegin;
    if (phase & NSEventPhaseBegan) return editor::ScrollPhase::Began;
    if (phase & NSEventPhaseEnded) return editor::ScrollPhase::Ended;
    if (phase & NSEventPhaseCancelled) return editor::ScrollPhase::Cancelled;
    if (phase & (NSEventPhaseChanged | NSEventPhaseStationary)) return editor::ScrollPhase::Changed;
    return editor::ScrollPhase::Unphased;
}

// A trackpad's or Magic Mouse's scroll (precise deltas): the views pan with it, where a wheel's
// notches zoom them (widget/CanvasNavigation.h). imgui_impl_osx still turns both into ImGui's wheel
// for the lists. scrollingDelta already follows the user's natural scrolling setting.
void addTrackpadScroll(NSEvent* event) {
    if (!event.hasPreciseScrollingDeltas) return;
    const bool momentum = event.momentumPhase != NSEventPhaseNone;
    editor::PointerGestures::addPreciseScroll(static_cast<float>(event.scrollingDeltaX), static_cast<float>(event.scrollingDeltaY),
                                              momentum ? editor::ScrollPhase::Unphased : scrollPhase(event.phase), momentum,
                                              event.timestamp);
}

void handleBackendEvent(NSEvent* event) {
    if (!backend) return;
    switch (event.type) {
        case NSEventTypeTabletPoint:
        case NSEventTypeTabletProximity:
            updatePenPressure(event);
            requestRedraw();
            break;
        case NSEventTypeMouseMoved:
        case NSEventTypeLeftMouseDragged:
        case NSEventTypeRightMouseDragged:
        case NSEventTypeOtherMouseDragged:
            updatePenPressure(event);
            if (WindowMac::isCursorCaptured()) {
                backend->rawMouseX += event.deltaX;
                backend->rawMouseY += event.deltaY;
            } else {
                confinePointerToWindow();
            }
            requestRedraw();
            break;
        case NSEventTypeLeftMouseDown:
        case NSEventTypeLeftMouseUp:
        case NSEventTypeRightMouseDown:
        case NSEventTypeRightMouseUp:
        case NSEventTypeOtherMouseDown:
        case NSEventTypeOtherMouseUp:
            // a press with the system's own click count: a double click is counted by it, not by the
            // frames that took the two presses (util/DoubleClicks.h)
            if (event.type == NSEventTypeLeftMouseDown || event.type == NSEventTypeRightMouseDown || event.type == NSEventTypeOtherMouseDown) {
                const int button = event.type == NSEventTypeLeftMouseDown ? 0 : event.type == NSEventTypeRightMouseDown ? 1 : static_cast<int>(event.buttonNumber);
                editor::DoubleClicks::press(button, event.timestamp, 0.0f, 0.0f, static_cast<int>(event.clickCount));
            }
            updatePenPressure(event);
            requestRedraw();
            break;
        case NSEventTypeScrollWheel:
            addTrackpadScroll(event);
            requestRedraw();
            break;
        case NSEventTypeMagnify:
            editor::PointerGestures::addMagnify(static_cast<float>(event.magnification));
            requestRedraw();
            break;
        case NSEventTypeRotate:
            editor::PointerGestures::addRotate(event.rotation);
            requestRedraw();
            break;
        case NSEventTypeSmartMagnify:
            editor::PointerGestures::addSmartMagnify();
            requestRedraw();
            break;
        case NSEventTypeKeyDown:
        case NSEventTypeKeyUp:
        case NSEventTypeFlagsChanged:
            requestRedraw();
            break;
        default:
            break;
    }
}

void applicationBecameActive() {
    if (!backend) return;
    backend->applicationActive = true;
    requestRedraw();
    if (!backend->mouseControlSuspended)
        editor::Backend::setMouseMode(backend->gameMouseMode);
}

void applicationResignedActive() {
    if (!backend) return;
    backend->applicationActive = false;
    releaseCapturedCursor(true);
    WindowMac::setCursorHidden(false);
    if (ImGui::GetCurrentContext())
        ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
}

NSString* functionKeyEquivalent(int number) {
    unichar key = 0;
    switch (number) {
        case 1: key = NSF1FunctionKey; break;
        case 2: key = NSF2FunctionKey; break;
        case 3: key = NSF3FunctionKey; break;
        case 4: key = NSF4FunctionKey; break;
        case 5: key = NSF5FunctionKey; break;
        case 6: key = NSF6FunctionKey; break;
        case 7: key = NSF7FunctionKey; break;
        case 8: key = NSF8FunctionKey; break;
        case 9: key = NSF9FunctionKey; break;
        case 10: key = NSF10FunctionKey; break;
        case 11: key = NSF11FunctionKey; break;
        case 12: key = NSF12FunctionKey; break;
        default: return @"";
    }
    return [NSString stringWithCharacters:&key length:1];
}

#if defined(JASPERENGINE_NATIVE_MENU)

void applyShortcut(NSMenuItem* menuItem, const std::string& shortcut) {
    if (shortcut.empty()) return;
    NSEventModifierFlags modifiers = 0;
    std::string key;
    size_t start = 0;
    while (start <= shortcut.size()) {
        const size_t plus = shortcut.find('+', start);
        const std::string token = shortcut.substr(
            start, plus == std::string::npos ? std::string::npos : plus - start);
        if (token == "Ctrl" || token == "Cmd")
            modifiers |= NSEventModifierFlagCommand;
        // the Control key (Chord::format names ImGuiMod_Super so on macOS)
        else if (token == "Control" || token == "Super")
            modifiers |= NSEventModifierFlagControl;
        else if (token == "Shift")
            modifiers |= NSEventModifierFlagShift;
        else if (token == "Alt" || token == "Option")
            modifiers |= NSEventModifierFlagOption;
        else
            key = token;
        if (plus == std::string::npos) break;
        start = plus + 1;
    }

    NSString* equivalent = @"";
    if (key.size() > 1 && key[0] == 'F') {
        const int number = std::atoi(key.c_str() + 1);
        equivalent = functionKeyEquivalent(number);
    } else if (key == "Delete") {
        // The Mac Delete key sends backspace, not forward delete.
        const unichar deleteKey = NSDeleteCharacter;
        equivalent = [NSString stringWithCharacters:&deleteKey length:1];
    } else if (!key.empty()) {
        equivalent = [stringFromUtf8(key) lowercaseString];
    }
    menuItem.keyEquivalent = equivalent;
    menuItem.keyEquivalentModifierMask = modifiers;
}

bool appendMenuItems(NSMenu* menu,
                     const std::vector<PlatformMenuItem>& items,
                     bool applicationMenu = false) {
    bool separatorPending = false;
    for (const PlatformMenuItem& item : items) {
        if (!applicationMenu && item.role != PlatformMenuRole::None) continue;
        if (item.type == PlatformMenuItemType::Separator) {
            separatorPending = menu.numberOfItems > 0;
            continue;
        }
        if (separatorPending) {
            [menu addItem:NSMenuItem.separatorItem];
            separatorPending = false;
        }

        NSMenuItem* menuItem = [[NSMenuItem alloc]
            initWithTitle:stringFromUtf8(item.label)
                   action:nil
            keyEquivalent:@""];
        menuItem.enabled = item.enabled;
        menuItem.state = item.checked ? NSControlStateValueOn
                                      : NSControlStateValueOff;
        if (item.type == PlatformMenuItemType::Submenu) {
            NSMenu* submenu = [[NSMenu alloc] initWithTitle:menuItem.title];
            submenu.autoenablesItems = NO;
            if (!appendMenuItems(submenu, item.children)) return false;
            menuItem.submenu = submenu;
        } else {
            const NSInteger command = backend->menu.nextCommand++;
            backend->menu.commands.emplace(command, item.command);
            menuItem.tag = command;
            menuItem.target = backend->menuTarget;
            menuItem.action = @selector(performEditorCommand:);
            applyShortcut(menuItem, item.shortcut);
        }
        [menu addItem:menuItem];
    }
    return true;
}

#endif

void appendApplicationMenu(NSMenu* mainMenu, const std::vector<PlatformMenuItem>& applicationItems = {}) {
    NSString* applicationName = @"JasperEngine";
    NSMenuItem* root = [[NSMenuItem alloc]
        initWithTitle:applicationName action:nil keyEquivalent:@""];
    NSMenu* menu = [[NSMenu alloc] initWithTitle:applicationName];
    menu.autoenablesItems = NO;

#if defined(JASPERENGINE_NATIVE_MENU)
    if (!applicationItems.empty()) {
        appendMenuItems(menu, applicationItems, true);
        [menu addItem:NSMenuItem.separatorItem];
    }
#else
    (void)applicationItems;
#endif

    NSMenuItem* hide = [[NSMenuItem alloc]
        initWithTitle:[@"Hide " stringByAppendingString:applicationName]
               action:@selector(hide:)
        keyEquivalent:@"h"];
    hide.target = NSApp;
    hide.keyEquivalentModifierMask = NSEventModifierFlagCommand;
    [menu addItem:hide];

    NSMenuItem* hideOthers = [[NSMenuItem alloc]
        initWithTitle:@"Hide Others"
               action:@selector(hideOtherApplications:)
        keyEquivalent:@"h"];
    hideOthers.target = NSApp;
    hideOthers.keyEquivalentModifierMask =
        NSEventModifierFlagCommand | NSEventModifierFlagOption;
    [menu addItem:hideOthers];

    NSMenuItem* showAll = [[NSMenuItem alloc]
        initWithTitle:@"Show All"
               action:@selector(unhideAllApplications:)
        keyEquivalent:@""];
    showAll.target = NSApp;
    [menu addItem:showAll];
    [menu addItem:NSMenuItem.separatorItem];

    NSMenuItem* quit = [[NSMenuItem alloc]
        initWithTitle:[@"Quit " stringByAppendingString:applicationName]
               action:@selector(requestEditorQuit:)
        keyEquivalent:@"q"];
    quit.target = backend->menuTarget;
    quit.keyEquivalentModifierMask = NSEventModifierFlagCommand;
    [menu addItem:quit];

    root.submenu = menu;
    [mainMenu addItem:root];
}

#if defined(JASPERENGINE_NATIVE_MENU)

// What every Mac app's Window menu starts with: Minimize (Cmd+M) and Zoom go to the key window
// (the editor's or a floating panel's) through the responder chain; the editor's windows follow
void appendStandardWindowItems(NSMenu* menu) {
    NSMenuItem* minimize = [[NSMenuItem alloc] initWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    minimize.keyEquivalentModifierMask = NSEventModifierFlagCommand;
    [menu addItem:minimize];
    NSMenuItem* zoom = [[NSMenuItem alloc] initWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [menu addItem:zoom];
    [menu addItem:NSMenuItem.separatorItem];
}

bool rebuildNativeMenu(const PlatformMenuModel& model) {
    if (!backend || !backend->menuTarget) return false;
    backend->menu.commands.clear();
    backend->menu.nextCommand = 1;

    NSMenu* mainMenu = [[NSMenu alloc] initWithTitle:@"Main Menu"];
    mainMenu.autoenablesItems = NO;
    std::vector<PlatformMenuItem> applicationItems;
    // The model retains the normal File/Edit/Help placement for ImGui backends.
    for (PlatformMenuRole role : {PlatformMenuRole::About, PlatformMenuRole::Settings}) {
        for (const PlatformMenuItem& topLevel : model.menus) {
            for (const PlatformMenuItem& item : topLevel.children) {
                if (item.role != role) continue;
                if (!applicationItems.empty()) {
                    PlatformMenuItem separator;
                    separator.type = PlatformMenuItemType::Separator;
                    applicationItems.push_back(separator);
                }
                PlatformMenuItem applicationItem = item;
                if (role == PlatformMenuRole::Settings) {
                    applicationItem.label = "Settings...";
                    applicationItem.shortcut = "Cmd+,";
                }
                applicationItems.push_back(std::move(applicationItem));
            }
        }
    }
    appendApplicationMenu(mainMenu, applicationItems);
    for (const PlatformMenuItem& topLevel : model.menus) {
        NSMenuItem* root = [[NSMenuItem alloc]
            initWithTitle:stringFromUtf8(topLevel.label)
                   action:nil
            keyEquivalent:@""];
        root.enabled = topLevel.enabled;
        NSMenu* submenu = [[NSMenu alloc] initWithTitle:root.title];
        submenu.autoenablesItems = NO;
        if (topLevel.label == "Window") appendStandardWindowItems(submenu);
        if (!appendMenuItems(submenu, topLevel.children)) return false;
        if (topLevel.label == "Window") {
            [submenu addItem:NSMenuItem.separatorItem];
            NSMenuItem* front = [[NSMenuItem alloc] initWithTitle:@"Bring All to Front" action:@selector(arrangeInFront:) keyEquivalent:@""];
            front.target = NSApp;
            [submenu addItem:front];
        }
        root.submenu = submenu;
        [mainMenu addItem:root];
    }
    NSApp.mainMenu = mainMenu;
    backend->menu.model = model;
    requestRedraw();
    return true;
}

#endif

bool initializeFrameDescriptor() {
    MTLTextureDescriptor* colorDescriptor = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                    width:1
                                   height:1
                                mipmapped:NO];
    colorDescriptor.usage = MTLTextureUsageRenderTarget;
    colorDescriptor.storageMode = MTLStorageModePrivate;
    backend->frameColorTexture =
        [backend->device newTextureWithDescriptor:colorDescriptor];

    if (!backend->frameColorTexture) return false;
    backend->frameDescriptor = [MTLRenderPassDescriptor renderPassDescriptor];
    backend->frameDescriptor.colorAttachments[0].texture =
        backend->frameColorTexture;
    return true;
}

bool acquireMainWindowDrawable() {
    if (!backend || !backend->view) return false;
    if (backend->frameDrawable) return true;

    syncDrawableSize();
    CAMetalLayer* layer = static_cast<CAMetalLayer*>(backend->view.layer);
    backend->frameDrawable = [layer nextDrawable];
    if (!backend->frameDrawable) return false;
    backend->frameDescriptor.colorAttachments[0].texture =
        backend->frameDrawable.texture;
    return true;
}

bool renderMainWindow(ImDrawData* drawData) {
    if (!backend || !backend->view || !backend->commandQueue) return false;
    if (!acquireMainWindowDrawable()) return false;
    MTLRenderPassDescriptor* pass = backend->frameDescriptor;
    id<CAMetalDrawable> drawable = backend->frameDrawable;

    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(
        0.45, 0.55, 0.60, 1.0);
    id<MTLCommandBuffer> commandBuffer =
        [backend->commandQueue commandBuffer];
    id<MTLRenderCommandEncoder> encoder =
        [commandBuffer renderCommandEncoderWithDescriptor:pass];
    if (!commandBuffer || !encoder) return false;
    ImGui_ImplMetal_RenderDrawData(drawData, commandBuffer, encoder);
    [encoder endEncoding];
    [commandBuffer presentDrawable:drawable];
    [commandBuffer commit];
    // MTKView's currentDrawable is scoped to its delegate-driven draw callback.
    // This backend owns a manual event/render loop, so acquire from CAMetalLayer
    // and release explicitly after each presentation to avoid presenting the
    // same cached MTKView drawable again on the next loop iteration.
    backend->frameDrawable = nil;
    backend->frameDescriptor.colorAttachments[0].texture =
        backend->frameColorTexture;
    return true;
}

void processEvents(NSDate* deadline) {
    NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                      untilDate:deadline
                                         inMode:NSDefaultRunLoopMode
                                        dequeue:YES];
    while (event) {
        [NSApp sendEvent:event];
        event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                  untilDate:NSDate.distantPast
                                     inMode:NSDefaultRunLoopMode
                                    dequeue:YES];
    }
    [NSApp updateWindows];
}

bool renderEditorFrame() {
    if (!backend || !backend->renderingReady || backend->frameInProgress)
        return false;

    const bool visible = !backend->window.miniaturized &&
        (backend->window.occlusionState & NSWindowOcclusionStateVisible) != 0;
    if (!visible) return false;

    backend->frameInProgress = true;
    syncDrawableSize();
    if (!acquireMainWindowDrawable()) {
        backend->frameInProgress = false;
        return false;
    }

    ImGui_ImplMetal_NewFrame(backend->frameDescriptor);
    ImGui_ImplOSX_NewFrame(backend->view);
    // A screen-change notification can rebuild the list between frames.
    normalizeMonitorDpiScale();
    applyRelativeMouseData();
    editor::App& app = editor::Backend::getApp();
    // the system's CJK and emoji fonts join the editor's fonts between frames, once found
    app.applySystemFonts();
    editor::PointerGestures::beginFrame();
    ImGui::NewFrame();
    // the clicks this frame took, counted by the OS's times (a double click across slow frames)
    editor::DoubleClicks::apply(ImGui::GetIO());

    app.engineRender();
    app.show();

    ImGui::Render();
    renderMainWindow(ImGui::GetDrawData());
    ImGuiIO& io = ImGui::GetIO();
    if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }
    backend->frameInProgress = false;
    return true;
}

bool renderLiveResizeFrame() {
    return backend && backend->liveResizeActive && renderEditorFrame();
}

void stopLiveResizeTimer() {
    if (!backend) return;
    backend->liveResizeActive = false;
    if (!backend->liveResizeTimer) return;
    [backend->liveResizeTimer invalidate];
    backend->liveResizeTimer = nil;
}

void startLiveResizeTimer() {
    if (!backend) return;
    backend->liveResizeActive = true;
    if (backend->liveResizeTimer) return;
    const NSTimeInterval interval = std::max(backend->framePeriod, 1.0 / 120.0);
    backend->liveResizeTimer = [NSTimer
        timerWithTimeInterval:interval
                      repeats:YES
                        block:^(NSTimer*) {
                            renderLiveResizeFrame();
                        }];
    [[NSRunLoop mainRunLoop] addTimer:backend->liveResizeTimer
                              forMode:NSEventTrackingRunLoopMode];
}

void waitForGpu() {
    if (!backend || !backend->commandQueue) return;
    id<MTLCommandBuffer> commandBuffer =
        [backend->commandQueue commandBuffer];
    [commandBuffer commit];
    [commandBuffer waitUntilCompleted];
}

} // namespace

@interface JasperEngineEditorApplicationDelegate : NSObject <NSApplicationDelegate>
@end

@implementation JasperEngineEditorApplicationDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    (void)sender;
    if (backend) editor::Backend::getApp().exit();
    return NSTerminateCancel;
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
    (void)sender;
    return NO;
}

- (void)applicationDidBecomeActive:(NSNotification*)notification {
    (void)notification;
    applicationBecameActive();
}

- (void)applicationDidResignActive:(NSNotification*)notification {
    (void)notification;
    applicationResignedActive();
}
@end

@interface JasperEngineEditorWindowDelegate : NSObject <NSWindowDelegate>
@end

@implementation JasperEngineEditorWindowDelegate
- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (backend) editor::Backend::getApp().exit();
    return NO;
}

- (void)windowDidResize:(NSNotification*)notification {
    (void)notification;
    syncDrawableSize();
    requestRedraw();
    renderLiveResizeFrame();
}

- (void)windowWillStartLiveResize:(NSNotification*)notification {
    (void)notification;
    startLiveResizeTimer();
}

- (void)windowDidEndLiveResize:(NSNotification*)notification {
    (void)notification;
    stopLiveResizeTimer();
    syncDrawableSize();
    requestRedraw();
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    (void)notification;
    syncDrawableSize();
    requestRedraw();
}

- (void)windowDidChangeScreen:(NSNotification*)notification {
    (void)notification;
    updateFramePeriod();
    syncDrawableSize();
    requestRedraw();
}
@end

@interface JasperEngineEditorMenuTarget : NSObject
- (void)performEditorCommand:(id)sender;
- (void)requestEditorQuit:(id)sender;
@end

@implementation JasperEngineEditorMenuTarget
- (void)performEditorCommand:(id)sender {
    if (!backend || ![sender isKindOfClass:[NSMenuItem class]]) return;
    const NSInteger tag = [(NSMenuItem*)sender tag];
    const auto command = backend->menu.commands.find(tag);
    if (command != backend->menu.commands.end())
        backend->menu.pendingCommands.push_back(command->second);
    requestRedraw();
}

- (void)requestEditorQuit:(id)sender {
    (void)sender;
    if (backend) editor::Backend::getApp().exit();
}
@end

@interface JasperEngineEditorMetalView : MTKView <NSDraggingDestination>
@end

@implementation JasperEngineEditorMetalView
- (instancetype)initWithFrame:(NSRect)frameRect
                        device:(id<MTLDevice>)device {
    self = [super initWithFrame:frameRect device:device];
    if (self) {
        [self registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
        // NSTrackingEnabledDuringMouseDrag matters here: the fly camera hides the
        // cursor while the right button is held.
        [self addTrackingArea:[[NSTrackingArea alloc]
            initWithRect:NSZeroRect
                 options:NSTrackingCursorUpdate | NSTrackingActiveInKeyWindow |
                         NSTrackingInVisibleRect | NSTrackingEnabledDuringMouseDrag
                   owner:self
                userInfo:nil]];
    }
    return self;
}

- (void)cursorUpdate:(NSEvent*)event {
    // AppKit resets cursor rects mid-drag, which would undo the hide the fly
    // camera relies on; WindowMac reapplies its invisible cursor here.
    if (!WindowMac::applyHiddenCursorShape()) [super cursorUpdate:event];
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    (void)sender;
    if (backend) editor::Backend::getApp().handleExternalDragEnter();
    requestRedraw();
    return NSDragOperationCopy;
}

- (void)draggingExited:(id<NSDraggingInfo>)sender {
    (void)sender;
    if (backend) editor::Backend::getApp().handleExternalDragLeave();
    requestRedraw();
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSDictionary* options = @{
        NSPasteboardURLReadingFileURLsOnlyKey: @YES
    };
    NSArray<NSURL*>* urls = [sender.draggingPasteboard
        readObjectsForClasses:@[[NSURL class]]
                      options:options];
    std::vector<std::string> paths;
    paths.reserve(urls.count);
    for (NSURL* url in urls) {
        if (url.fileURL && url.path.UTF8String)
            paths.emplace_back(url.path.UTF8String);
    }
    if (backend && !paths.empty())
        editor::Backend::getApp().handleExternalDrop(paths);
    if (backend) editor::Backend::getApp().handleExternalDragLeave();
    requestRedraw();
    return !paths.empty();
}
@end

editor::App editor::Backend::app;

int editor::Backend::init(int argc, char* argv[]) {
    @autoreleasepool {
        setEditorHost(&app);
        app.initializeSettings();
        backend = new MacBackendData();

        WindowMac::setupApplication();
        backend->applicationDelegate =
            [[JasperEngineEditorApplicationDelegate alloc] init];
        backend->windowDelegate = [[JasperEngineEditorWindowDelegate alloc] init];
        backend->menuTarget = [[JasperEngineEditorMenuTarget alloc] init];
        NSApp.delegate = backend->applicationDelegate;

        backend->device = MTLCreateSystemDefaultDevice();
        if (!backend->device) {
            std::fprintf(stderr,
                         "Error: Metal is not supported on this Mac.\n");
            delete backend;
            backend = nullptr;
            return -1;
        }

        WindowMacConfig windowConfig;
        windowConfig.title = "JasperEngine";
        // Cocoa sizes windows in points, which are already scale independent.
        windowConfig.width = app.getInitialWindowWidth(1.0f);
        windowConfig.height = app.getInitialWindowHeight(1.0f);
        WindowMac::create(windowConfig);
        WindowMac::setWindowDelegate((__bridge void*)backend->windowDelegate);
        backend->window = (__bridge NSWindow*)WindowMac::nativeWindow();

        backend->view = [[JasperEngineEditorMetalView alloc]
            initWithFrame:backend->window.contentView.bounds
                   device:backend->device];
        backend->view.autoresizingMask =
            NSViewWidthSizable | NSViewHeightSizable;
        backend->view.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
        // ImGui doesn't need a depth attachment, and its Metal viewport backend
        // creates color-only layers. Keeping the main pipeline color-only makes
        // that same pipeline valid for detachable windows.
        backend->view.depthStencilPixelFormat = MTLPixelFormatInvalid;
        backend->view.sampleCount = 1;
        backend->view.paused = YES;
        backend->view.enableSetNeedsDisplay = NO;
        backend->view.autoResizeDrawable = YES;
        backend->view.clearColor = MTLClearColorMake(0.45, 0.55, 0.60, 1.0);
        WindowMac::setContentView((__bridge void*)backend->view);

        if (!initializeFrameDescriptor()) {
            std::fprintf(stderr,
                         "Error: Could not create Metal frame resources.\n");
            backend->window = nil;
            WindowMac::destroy();
            delete backend;
            backend = nullptr;
            return -1;
        }

        if (NFD_Init() != NFD_OKAY) {
            std::fprintf(stderr, "Error: NFD_Init failed: %s\n", NFD_GetError());
            backend->window = nil;
            WindowMac::destroy();
            delete backend;
            backend = nullptr;
            return -1;
        }
        nativeWindowHandle.type = NFD_WINDOW_HANDLE_TYPE_COCOA;
        nativeWindowHandle.handle = (__bridge void*)backend->window;

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        // the user's double-click speed (System Settings > Mouse), not ImGui's 0.3 s
        ImGui::GetIO().MouseDoubleClickTime = static_cast<float>([NSEvent doubleClickInterval]);
        const bool osxInitialized = ImGui_ImplOSX_Init(backend->view);
        bool metalInitialized = false;
        if (osxInitialized)
            metalInitialized = ImGui_ImplMetal_Init(backend->device);
        if (!metalInitialized) {
            std::fprintf(stderr,
                         "Error: Could not initialize Dear ImGui for macOS.\n");
            if (osxInitialized) ImGui_ImplOSX_Shutdown();
            ImGui::DestroyContext();
            NFD_Quit();
            backend->window = nil;
            WindowMac::destroy();
            delete backend;
            backend = nullptr;
            return -1;
        }

        ImGuiPlatformIO& platformIo = ImGui::GetPlatformIO();
        platformIo.Platform_GetWindowDpiScale = getWindowDpiScale;
        platformIo.Renderer_SetWindowSize = setViewportDrawableSize;
        normalizeMonitorDpiScale();

        NSEventMask eventMask = NSEventMaskMouseMoved |
            NSEventMaskLeftMouseDragged | NSEventMaskRightMouseDragged |
            NSEventMaskOtherMouseDragged | NSEventMaskLeftMouseDown |
            NSEventMaskLeftMouseUp | NSEventMaskRightMouseDown |
            NSEventMaskRightMouseUp | NSEventMaskOtherMouseDown |
            NSEventMaskOtherMouseUp | NSEventMaskScrollWheel |
            NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged |
            NSEventMaskTabletPoint | NSEventMaskTabletProximity |
            NSEventMaskMagnify | NSEventMaskRotate | NSEventMaskSmartMagnify;
        backend->eventMonitor = [NSEvent
            addLocalMonitorForEventsMatchingMask:eventMask
                                         handler:^NSEvent*(NSEvent* event) {
                handleBackendEvent(event);
                return event;
            }];

        app.setup();
        app.engineInit(argc, argv);
        app.engineViewLoaded();
        backend->commandQueue = (__bridge id<MTLCommandQueue>)
            sg_mtl_command_queue();
        if (!backend->commandQueue) {
            std::fprintf(stderr,
                         "Error: Could not get Sokol's Metal command queue.\n");
            if (backend->eventMonitor) {
                [NSEvent removeMonitor:backend->eventMonitor];
                backend->eventMonitor = nil;
            }
            app.engineViewDestroyed();
            ImGui_ImplMetal_Shutdown();
            ImGui_ImplOSX_Shutdown();
            ImGui::DestroyContext();
            NFD_Quit();
            backend->window = nil;
            WindowMac::destroy();
            delete backend;
            backend = nullptr;
            app.engineShutdown();
            return -1;
        }
        backend->renderingReady = true;
        [JasperEngineGameController start];

        [NSApp finishLaunching];
        WindowMac::show(false);
        WindowMac::applyInitialWindowMode(app.getInitialWindowMaximized(), false);
        updateFramePeriod();

        app.setLoadingPump([](bool render) {
            @autoreleasepool {
                processEvents(NSDate.distantPast);
                if (render && !backend->shouldClose)
                    renderEditorFrame();
            }
        });
        if (!backend->shouldClose)
            app.loadStartupProject();

        app.setWakeCallback([]() { postWakeEvent(); });
        Project* activeProject = app.getProject();
        double lastActivityTime = monotonicSeconds();
        bool currentFrameSync = true;
        FrameLimiter playLimiter;
        // when the next unfocused or hidden frame is due
        double frameDeadline = monotonicSeconds();

        while (!backend->shouldClose) {
            @autoreleasepool {
                const double frameStart = monotonicSeconds();
                const bool idleFrame = !app.isBenchmarkMode() && !app.wantsContinuousFrames() &&
                    frameStart - lastActivityTime > IDLE_ENTER_DELAY;
                NSDate* deadline = idleFrame
                    ? [NSDate dateWithTimeIntervalSinceNow:app.idleWaitSeconds(IDLE_WAIT_TIMEOUT)]
                    : NSDate.distantPast;
                processEvents(deadline);
                diag::heartbeat();
                if (backend->shouldClose) break;
                app.beforeFrame();
                if (backend->shouldClose) break;

                const bool minimized = backend->window.miniaturized;
                const bool visible = !minimized &&
                    (backend->window.occlusionState &
                     NSWindowOcclusionStateVisible) != 0;
                const bool focused = NSApp.active;
                const bool playSessionActive =
                    activeProject->isPlaySessionActive();
                // the window's focus reaches the game as Engine::onFocus
                editor::Platform::forwardHostFocus(focused, playSessionActive);
                // and whether it can be seen as Engine::onVisibilityChanged: a hidden (or covered)
                // window's game updates without drawing (runHiddenGameFrame below)
                app.setWindowVisible(visible);
                editor::Platform::forwardHostVisibility(visible, playSessionActive);
                // while playing, the game's Engine.vSyncCount decides
                const FramePacing& pacing = Engine::getFramePacing();
                const bool frameSync = app.isBenchmarkMode() ? false : (playSessionActive
                    ? pacing.swapInterval > 0
                    : AppSettings::getEditorVSyncEnabled());
                setMouseControlSuspended(playSessionActive &&
                    (!activeProject->isMainScenePlaying() || app.getPlayInput()->wantsEditorCursor()));

                const bool desiredFrameSync = focused && frameSync;
                if (desiredFrameSync != currentFrameSync) {
                    CAMetalLayer* layer =
                        static_cast<CAMetalLayer*>(backend->view.layer);
                    layer.displaySyncEnabled = desiredFrameSync;
                    currentFrameSync = desiredFrameSync;
                }

                // as EditorFrame::run (the other backends' loop): a frame asked for, a text field's
                // caret, the shaders and pipelines still being created off the render thread
                // (spec S32) and a due Auto Save backup (it runs in a frame) keep it drawing
                const bool frameRequest = app.consumeFrameRequest();
                const bool textFocused = ImGui::GetIO().WantTextInput;
                const bool renderRequested = playSessionActive || !idleFrame ||
                    backend->redrawRequested ||
                    app.hasPendingMainThreadTasks() || frameRequest || textFocused ||
                    !SystemRender::isGpuCreationIdle() || activeProject->isAutosaveDue();
                const bool frameReady = visible && renderRequested;

                if (frameReady)
                    acquireMainWindowDrawable();

                // The per-frame work of EditorFrame::run, which this loop had none of: the shaders
                // and pipelines created off the render thread were never published (a Lines
                // object waited forever for its shader, so no view finished loading and no
                // screenshot completed), no profiler frame was marked and editor_status counted
                // no frame
                if (frameReady){
                    FrameTimes::beginFrame();
                    JE_PROFILE_FRAME();
                    Engine::latchShaderTime();
                    Engine::updateGpuCreation();
                }

                backend->frameInProgress = true;
                ImGui_ImplMetal_NewFrame(backend->frameDescriptor);
                ImGui_ImplOSX_NewFrame(backend->view);
                // A screen-change notification can rebuild the list between frames.
                normalizeMonitorDpiScale();
                applyRelativeMouseData();
                app.applySystemFonts();
                editor::PointerGestures::beginFrame();
                ImGui::NewFrame();
                editor::DoubleClicks::apply(ImGui::GetIO());

                if (frameReady) {
                    app.engineRender();
                } else {
                    app.processMainThreadTasks();
                    // a playing game keeps running while the window can't be seen, as an exported one
                    if (!visible) app.runHiddenGameFrame();
                }
                app.show();

                ImGuiIO& io = ImGui::GetIO();
                bool typing = io.InputQueueCharacters.Size > 0;
                for (int key = ImGuiKey_NamedKey_BEGIN;
                     !typing && key < ImGuiKey_GamepadStart; ++key)
                    typing = ImGui::IsKeyDown(static_cast<ImGuiKey>(key));
                // Consumed apart from the test below, which short-circuits
                const bool appRedraw = app.consumeRedrawRequest();
                const bool activity =
                    io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f ||
                    io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f ||
                    editor::PointerGestures::frame().any() ||
                    // a text field stays active while it has the caret, which blinks at the idle
                    // rate (renderRequested keeps those frames), as EditorFrame
                    ImGui::IsAnyMouseDown() || typing ||
                    (ImGui::IsAnyItemActive() && !io.WantTextInput) || app.didRenderScene() ||
                    app.hasPendingMainThreadTasks() ||
                    backend->redrawRequested || appRedraw;
                backend->redrawRequested = false;
                if (activity) lastActivityTime = monotonicSeconds();

                ImGui::Render();
                if (frameReady)
                    FrameTimes::endFrameWork();
                if (visible && (renderRequested || activity))
                    renderMainWindow(ImGui::GetDrawData());

                if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
                    ImGui::UpdatePlatformWindows();
                    if (renderRequested || activity)
                        ImGui::RenderPlatformWindowsDefault();
                }
                backend->frameInProgress = false;
                if (frameReady)
                    app.recordFrameTime((monotonicSeconds() - frameStart) * 1000.0);

                // Engine.targetFrameRate without vsync: the game's frame limiter
                const bool playLimited = playSessionActive && !app.isBenchmarkMode() && visible &&
                    pacing.limiterFps > 0.0;
                if (playLimited) {
                    const double limit = focused || backend->framePeriod <= 0.0
                        ? pacing.limiterFps : std::min(pacing.limiterFps, 1.0 / backend->framePeriod);
                    playLimiter.wait(limit);
                } else {
                    playLimiter.reset();
                }
                if (!visible && !app.isBenchmarkMode() && app.isHiddenGameRunning()) {
                    // a hidden game's updates come at their own rate (at most 60 Hz): wake for
                    // the next one
                    const double wait = app.hiddenGameSecondsUntilDue();
                    if (wait > 0.0)
                        [NSThread sleepForTimeInterval:wait];
                    frameDeadline = monotonicSeconds();
                } else if (!playLimited && (!focused || !visible) && !app.isBenchmarkMode()) {
                    // Paced by deadline, so a late wake-up is made up on the next frame
                    // (EditorFrame::run)
                    const double now = monotonicSeconds();
                    frameDeadline += backend->framePeriod;
                    if (std::abs(frameDeadline - now) > backend->framePeriod)
                        frameDeadline = now;
                    if (frameDeadline > now)
                        [NSThread sleepForTimeInterval:frameDeadline - now];
                }
                if (app.consumeBenchmarkExit())
                    backend->shouldClose = true;
            }
        }

        backend->renderingReady = false;
        stopLiveResizeTimer();
        app.shutdownBackgroundWork();
        const NSSize finalSize = backend->window.contentView.bounds.size;
        app.saveWindowSettings(
            static_cast<int>(std::lround(finalSize.width)),
            static_cast<int>(std::lround(finalSize.height)),
            backend->window.zoomed, 1.0f);

        waitForGpu();
        if (backend->eventMonitor) {
            [NSEvent removeMonitor:backend->eventMonitor];
            backend->eventMonitor = nil;
        }
        showEditorCursor();
        ImGui_ImplMetal_Shutdown();
        ImGui_ImplOSX_Shutdown();
        ImGui::DestroyContext();
        app.engineViewDestroyed();
        backend->commandQueue = nil;
        NFD_Quit();
        backend->window = nil;
        WindowMac::destroy();
        NSApp.delegate = nil;
        nativeWindowHandle = {};
        delete backend;
        backend = nullptr;
        app.engineShutdown();
        return app.getExitCode();
    }
}

editor::App& editor::Backend::getApp() {
    return app;
}

void editor::Backend::disableMouseCursor() {
    captureEditorCursor();
}

void editor::Backend::enableMouseCursor() {
    if (!backend) return;
    if (backend->mouseControlSuspended) showEditorCursor();
    else setMouseMode(backend->gameMouseMode);
}

void editor::Backend::setMouseControlSuspended(bool suspended) {
    if (!backend || backend->mouseControlSuspended == suspended) return;
    backend->mouseControlSuspended = suspended;
    if (suspended) showEditorCursor();
    else setMouseMode(backend->gameMouseMode);
}

void editor::Backend::setMouseMode(MouseMode mode) {
    if (!backend) return;
    backend->gameMouseMode = mode;
    if (backend->mouseControlSuspended || !backend->applicationActive) return;
    switch (mode) {
        case MouseMode::CAPTURED: captureEditorCursor(); break;
        case MouseMode::CONFINED: confineEditorCursor(); break;
        case MouseMode::HIDDEN: applyHoverVisibility(true); break;
        case MouseMode::NORMAL: showEditorCursor(); break;
    }
}

void editor::Backend::setGameCursorInSceneRect(bool inSceneRect) {
    if (!backend) return;
    backend->gameCursorInSceneRect = inSceneRect;
    applyHoverVisibility();
}

void editor::Backend::closeWindow() {
    if (!backend) return;
    backend->shouldClose = true;
    postWakeEvent();
}

float editor::Backend::penPressure() {
    return nativePenPressure;
}

bool editor::Backend::supportsViewports() {
    return true;
}

bool editor::Backend::isTouchHost() {
    return false;
}

bool editor::Backend::isRunningOnWayland() {
    return false;
}

ImVec2 editor::Backend::sceneRenderScale(ImVec2 framebufferScale, float dpiScale) {
    (void)dpiScale;
    if (framebufferScale.x <= 0.0f) framebufferScale.x = 1.0f;
    if (framebufferScale.y <= 0.0f) framebufferScale.y = 1.0f;
    return framebufferScale;
}

float editor::Backend::setMainMenu(const PlatformMenuModel& model,
                                   PlatformMenuCallback callback) {
    if (!backend || !NSApp) return 0.0f;
#if !defined(JASPERENGINE_NATIVE_MENU)
    // Keep the application menu, macOS needs it for Quit and Hide, and let App
    // draw the editor menus with ImGui.
    (void)model;
    (void)callback;
    if (!NSApp.mainMenu) {
        NSMenu* mainMenu = [[NSMenu alloc] initWithTitle:@"Main Menu"];
        mainMenu.autoenablesItems = NO;
        appendApplicationMenu(mainMenu);
        NSApp.mainMenu = mainMenu;
    }
    return 0.0f;
#else
    if (backend->menu.model.menus != model.menus &&
        !rebuildNativeMenu(model))
        return 0.0f;

    std::vector<PlatformMenuCommand> pendingCommands;
    pendingCommands.swap(backend->menu.pendingCommands);
    for (const PlatformMenuCommand& command : pendingCommands)
        if (callback) callback(command);

    // The macOS menu bar is global and consumes no window client area.
    return -1.0f;
#endif
}

bool editor::Backend::nativeMenuHandlesKeyEquivalents() {
#if defined(JASPERENGINE_NATIVE_MENU)
    return backend && !backend->menu.model.menus.empty();
#else
    return false;
#endif
}

ImTextureID editor::Backend::getImGuiTexture(TextureRender* texture) {
    if (!texture || !texture->isCreated()) return ImTextureID{};
    return (ImTextureID)(intptr_t)texture->getMetalHandler();
}

sg_environment editor::Backend::getSokolEnvironment() {
    sg_environment environment{};
    environment.defaults.sample_count = 1;
    environment.defaults.color_format = SG_PIXELFORMAT_BGRA8;
    environment.defaults.depth_format = SG_PIXELFORMAT_DEPTH_STENCIL;
    environment.metal.device = (__bridge const void*)backend->device;
    return environment;
}

sg_swapchain editor::Backend::getSokolSwapchain() {
    sg_swapchain swapchain{};
    if (!backend || !backend->view) return swapchain;
    CAMetalLayer* layer = static_cast<CAMetalLayer*>(backend->view.layer);
    const CGSize size = layer.drawableSize;
    swapchain.width = static_cast<int>(size.width);
    swapchain.height = static_cast<int>(size.height);
    swapchain.sample_count = 1;
    swapchain.color_format = SG_PIXELFORMAT_BGRA8;
    swapchain.depth_format = SG_PIXELFORMAT_NONE;
    swapchain.metal.current_drawable =
        (__bridge const void*)backend->frameDrawable;
    swapchain.metal.depth_stencil_texture = nullptr;
    swapchain.metal.msaa_color_texture = nullptr;
    return swapchain;
}

void editor::Backend::updateWindowTitle(const std::string& projectName) {
    const std::string title = projectName.empty()
        ? "Empty project - JasperEngine"
        : projectName + " - JasperEngine";
    WindowMac::setTitle(title);
}

void* editor::Backend::getNFDWindowHandle() {
    return &nativeWindowHandle;
}
