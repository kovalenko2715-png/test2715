// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef MICROPHONEANDROID_H
#define MICROPHONEANDROID_H

#include <jni.h>

namespace jasperengine {

    // NativeEngine::setupJNI: finds JasperPlatform's microphone permission methods through the
    // activity's class loader and keeps the references the game thread calls them with. Until it
    // ran, the microphone's permission is unavailable.
    void microphoneAndroidSetup(JNIEnv* env, jobject activity);

}

#endif // MICROPHONEANDROID_H
