// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <game-activity/native_app_glue/android_native_app_glue.h>

#include <android/log.h>
#include <errno.h>
#include <jni.h>
#include <string.h>
#include <unistd.h>

#include "NativeEngine.h"
#include "util/EngineRunGuard.h"

extern "C" {
void android_main(struct android_app* state);
};

namespace {

    // MainActivity.isEngineDeferred(): set by the activity before its native side starts (it
    // decides in onCreate, before GameActivity starts this thread), so this thread reads the
    // value of its own instance
    bool engineDeferred(struct android_app* app) {
        JavaVM* vm = app->activity->vm;
        JNIEnv* env = nullptr;
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return false;
        bool deferred = false;
        jclass activityClass = env->GetObjectClass(app->activity->javaGameActivity);
        jmethodID method = env->GetMethodID(activityClass, "isEngineDeferred", "()Z");
        if (method) {
            deferred = env->CallBooleanMethod(app->activity->javaGameActivity, method) == JNI_TRUE;
        }
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            deferred = false;
        }
        env->DeleteLocalRef(activityClass);
        vm->DetachCurrentThread();
        return deferred;
    }

    // The glue's onPause blocks the UI thread until this thread reads APP_CMD_PAUSE
    // (android_app_set_activity_state), so a frame stuck in the GPU driver (a swap waiting on a
    // slow GPU) held the UI thread past the window's focus loss, and Android raised an ANR
    // (#1274). The wait guarded nothing: the glue releases the UI thread as soon as the command is
    // read, before NativeEngine pauses, and the window stays valid until onSurfaceDestroyed, whose
    // wait is kept. The command keeps its place in the pipe, ahead of the stop and the window's end.
    void postPauseWithoutWaiting(GameActivity* activity) {
        auto* app = static_cast<struct android_app*>(activity->instance);
        const int8_t cmd = APP_CMD_PAUSE;
        if (TEMP_FAILURE_RETRY(write(app->msgwrite, &cmd, sizeof(cmd))) != sizeof(cmd)) {
            __android_log_print(ANDROID_LOG_ERROR, "JasperEngine", "could not post the pause to the native thread: %s",
                                strerror(errno));
        }
    }

    // An instance without the engine until it is destroyed (MainActivity recreates it once the
    // run of the other instance has ended): the glue's commands are acknowledged, so the activity's
    // lifecycle on the UI thread never waits on this thread (android_native_app_glue.c's
    // android_app_set_activity_state and android_app_set_window block until they are), and its
    // input is dropped. Nothing is drawn: the window stays as the system made it.
    void runWithoutEngine(struct android_app* app) {
        app->onAppCmd = nullptr;
        while (!app->destroyRequested) {
            int events;
            struct android_poll_source* source = nullptr;
            // input is not signalled through the looper: emptied every 100 ms
            if (ALooper_pollOnce(100, nullptr, &events, (void**) &source) >= 0 && source != nullptr) {
                source->process(app, source);
            }
            struct android_input_buffer* input = android_app_swap_input_buffers(app);
            if (input != nullptr) {
                android_app_clear_motion_events(input);
                android_app_clear_key_events(input);
            }
            app->textInputState = 0;
        }
    }

}

// MainActivity.endProcessNative: the end of the process of a game that quit (End Process On Quit),
// once its engine run has ended. _exit, not exit: no C++ static destructor runs (a native game's
// global Scene, while the system's and the libraries' threads still live), no Java shutdown hook;
// the system records a self exit with status 0, not a crash
extern "C" JNIEXPORT void JNICALL
Java_com_jaspergameengine_jasperengine_MainActivity_endProcessNative(JNIEnv*, jclass) {
    _exit(0);
}

void android_main(struct android_app* app) {
    // before this thread reads APP_CMD_START, which onStart waits for: onPause, after onStart on the
    // UI thread, reads the callback this thread wrote
    app->activity->callbacks->onPause = postPauseWithoutWaiting;
    if (engineDeferred(app)) {
        __android_log_print(ANDROID_LOG_INFO, "JasperEngine",
                            "engine run deferred: another MainActivity instance holds the engine (this one starts it once that run has ended)");
        runWithoutEngine(app);
        return;
    }
    // the native side's own guard, whatever the activities decided: never a second run on the
    // process-wide state
    if (!jasperengine::EngineRunGuard::tryEnter()) {
        __android_log_print(ANDROID_LOG_ERROR, "JasperEngine",
                            "engine run refused: another run is live in this process (a second MainActivity started one "
                            "without waiting); this activity shows nothing");
        runWithoutEngine(app);
        return;
    }
    __android_log_print(ANDROID_LOG_INFO, "JasperEngine", "engine run started (live runs: %d)",
                        jasperengine::EngineRunGuard::liveRuns());
    NativeEngine *engine = new NativeEngine(app);
    engine->gameLoop();
    delete engine;
    jasperengine::EngineRunGuard::leave();
    __android_log_print(ANDROID_LOG_INFO, "JasperEngine", "engine run ended (live runs: %d)",
                        jasperengine::EngineRunGuard::liveRuns());
}
