// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Android's microphone (docs/specs/microphone-capture.md R10): RECORD_AUDIO's runtime permission
// through JasperPlatform (JNI, on the game thread) and miniaudio's AAudio or OpenSL ES capture device.
// The prompt and its answer are Android's; the manifest has the permission only when the project
// declares microphone use, so an undeclared game's request is refused by Android too.

#include "MicrophoneAndroid.h"

#include "Log.h"
#include "audio/MicrophoneBackend.h"

using namespace jasperengine;

namespace {

    JavaVM* microphoneVm = nullptr;
    jclass microphonePlatformClass = nullptr;
    jobject microphoneActivity = nullptr;
    jmethodID microphonePermissionMethod = nullptr;
    jmethodID microphoneRequestMethod = nullptr;

    // the game thread is attached (NativeEngine): only it calls these
    JNIEnv* microphoneEnv() {
        if (!microphoneVm) return nullptr;
        JNIEnv* env = nullptr;
        return microphoneVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK ? env : nullptr;
    }

    bool microphoneException(JNIEnv* env) {
        if (!env->ExceptionCheck()) return false;
        env->ExceptionDescribe();
        env->ExceptionClear();
        return true;
    }

    class AndroidMicrophone : public MicrophoneBackend {
    public:
        MicrophonePermission getPermission() override {
            JNIEnv* env = microphoneEnv();
            if (!env || !microphonePermissionMethod) return MicrophonePermission::Unavailable;
            const jint state = env->CallStaticIntMethod(microphonePlatformClass, microphonePermissionMethod, microphoneActivity);
            if (microphoneException(env)) return MicrophonePermission::Unavailable;
            return state == 1 ? MicrophonePermission::Granted : state == 2 ? MicrophonePermission::Denied : MicrophonePermission::Undetermined;
        }

        void requestPermission() override {
            JNIEnv* env = microphoneEnv();
            if (!env || !microphoneRequestMethod) return;
            env->CallStaticVoidMethod(microphonePlatformClass, microphoneRequestMethod, microphoneActivity);
            microphoneException(env);
        }

        std::vector<std::string> getDevices() override {
            // AAudio and OpenSL ES name no device: the default one
            return {"Default"};
        }

        MicrophoneOpenResult open(const std::string&, uint32_t sampleRate, MicrophoneBuffer& buffer, uint32_t& openedRate,
                                  std::string& error) override {
            return microphonedevice::open("", sampleRate, buffer, openedRate, error);
        }

        bool isLost() override { return microphonedevice::isLost(); }
        void close() override { microphonedevice::close(); }
    };

}

void jasperengine::microphoneAndroidSetup(JNIEnv* env, jobject activity){
    if (!env || !activity) return;
    env->GetJavaVM(&microphoneVm);

    // FindClass on a native thread sees only the system classes: the activity's class loader
    jclass activityClass = env->GetObjectClass(activity);
    jmethodID getClassLoader = env->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = getClassLoader ? env->CallObjectMethod(activity, getClassLoader) : nullptr;
    jclass loaderClass = env->FindClass("java/lang/ClassLoader");
    jmethodID loadClass = loaderClass ? env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;") : nullptr;
    jstring name = env->NewStringUTF("com.jaspergameengine.jasperengine.JasperPlatform");
    jclass found = (loader && loadClass) ? (jclass)env->CallObjectMethod(loader, loadClass, name) : nullptr;
    if (microphoneException(env)) found = nullptr;
    env->DeleteLocalRef(name);
    if (loaderClass) env->DeleteLocalRef(loaderClass);
    if (loader) env->DeleteLocalRef(loader);
    env->DeleteLocalRef(activityClass);

    // an activity made again: its references replace the old ones
    if (microphonePlatformClass) env->DeleteGlobalRef(microphonePlatformClass);
    if (microphoneActivity) env->DeleteGlobalRef(microphoneActivity);
    microphonePlatformClass = nullptr;
    microphoneActivity = nullptr;
    microphonePermissionMethod = nullptr;
    microphoneRequestMethod = nullptr;
    if (!found) return;
    microphonePlatformClass = (jclass)env->NewGlobalRef(found);
    env->DeleteLocalRef(found);
    microphoneActivity = env->NewGlobalRef(activity);
    microphonePermissionMethod = env->GetStaticMethodID(microphonePlatformClass, "getMicrophonePermission", "(Landroid/app/Activity;)I");
    if (microphoneException(env)) microphonePermissionMethod = nullptr;
    microphoneRequestMethod = env->GetStaticMethodID(microphonePlatformClass, "requestMicrophonePermission", "(Landroid/app/Activity;)V");
    if (microphoneException(env)) microphoneRequestMethod = nullptr;
    if (!microphonePermissionMethod || !microphoneRequestMethod) Log::warn("Microphone: JasperPlatform has no microphone permission methods");
}

std::unique_ptr<MicrophoneBackend> jasperengine::createPlatformMicrophoneBackend(){
    return std::make_unique<AndroidMicrophone>();
}
