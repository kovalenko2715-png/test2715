// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
// The Android editor host's JNI bridge: the activity and JasperPlatform statics its
// HostServices implementation and clipboard callbacks call (see HostServicesAndroid.cpp).
// The game player does not link this file: JasperEngineAndroid reads the same Java side
// through NativeEngine's JniData instead.

#ifndef HostServicesAndroid_h
#define HostServicesAndroid_h

#include <jni.h>

#include <string>

namespace jasperengine::androidhost {

    // Caches the JavaVM, a global reference to the activity and the JasperPlatform /
    // activity method IDs. Called once on the editor's main (native) thread, which stays
    // attached afterwards; other threads attach for one call at a time. False when the
    // activity does not provide the Java side (every service then reports its default).
    bool setup(JNIEnv* env, jobject activity);

    // The activity's clipboard (ClipboardManager on the UI thread). The editor's ImGui
    // platform callbacks, on the main thread only.
    bool setClipboardText(const std::string& text);
    std::string getClipboardText();

}

#endif /* HostServicesAndroid_h */
