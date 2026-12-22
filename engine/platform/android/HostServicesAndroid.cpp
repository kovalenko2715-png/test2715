// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
// HostServices for the Android editor host (engine/platform/common/HostServices.h): the
// same JasperPlatform statics the game player calls through NativeEngine, cached here for
// the editor, whose System is editor::Platform. setup() runs on the host thread at start;
// every service attaches its calling thread when it has to.

#include "HostServicesAndroid.h"

#include "HostServices.h"

using namespace jasperengine;

namespace {

    JavaVM* gAndroidHostVm = nullptr;
    jobject gAndroidHostActivity = nullptr;
    jclass gAndroidHostPlatformClass = nullptr;

    jmethodID gAndroidHostOpenUrl = nullptr;
    jmethodID gAndroidHostGetLocales = nullptr;
    jmethodID gAndroidHostGetRegion = nullptr;
    jmethodID gAndroidHostGetOsRelease = nullptr;
    jmethodID gAndroidHostGetDeviceModel = nullptr;
    jmethodID gAndroidHostGetMemoryMiB = nullptr;
    jmethodID gAndroidHostGetReachability = nullptr;
    jmethodID gAndroidHostGetScreenDpi = nullptr;
    jmethodID gAndroidHostGetRefreshRate = nullptr;
    jmethodID gAndroidHostSetKeepScreenOn = nullptr;
    jmethodID gAndroidHostSetClipboardText = nullptr;
    jmethodID gAndroidHostGetClipboardText = nullptr;

    // The calling thread's JNIEnv (see JasperEngineAndroid.cpp's scoped env): the host
    // thread stays attached from setup(); the engine's other threads attach per call.
    class AndroidHostScopedJniEnv {
    public:
        explicit AndroidHostScopedJniEnv() {
            if (!gAndroidHostVm) return;
            const jint result = gAndroidHostVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
            if (result == JNI_EDETACHED) {
                if (gAndroidHostVm->AttachCurrentThread(&env, nullptr) == JNI_OK)
                    attached = true;
                else
                    env = nullptr;
            } else if (result != JNI_OK) {
                env = nullptr;
            }
        }

        ~AndroidHostScopedJniEnv() {
            if (attached)
                gAndroidHostVm->DetachCurrentThread();
        }

        AndroidHostScopedJniEnv(const AndroidHostScopedJniEnv&) = delete;
        AndroidHostScopedJniEnv& operator=(const AndroidHostScopedJniEnv&) = delete;

        JNIEnv* get() const { return env; }
        explicit operator bool() const { return env != nullptr; }

    private:
        JNIEnv* env = nullptr;
        bool attached = false;
    };

    bool androidHostClearException(JNIEnv* env) {
        if (env && env->ExceptionCheck()) {
            env->ExceptionClear();
            return true;
        }
        return false;
    }

    std::string androidHostCallString(JNIEnv* env, jobject target, jmethodID method, bool withActivityArgument) {
        if (!env || !target || !method) return std::string();
        jstring value = nullptr;
        if (withActivityArgument)
            value = static_cast<jstring>(env->CallStaticObjectMethod(gAndroidHostPlatformClass, method, target));
        else
            value = static_cast<jstring>(env->CallStaticObjectMethod(gAndroidHostPlatformClass, method));
        if (androidHostClearException(env) || !value) return std::string();
        const char* utf = env->GetStringUTFChars(value, nullptr);
        std::string result = utf ? utf : "";
        if (utf) env->ReleaseStringUTFChars(value, utf);
        env->DeleteLocalRef(value);
        return result;
    }

    std::string androidHostOsRelease(JNIEnv* env) {
        return androidHostCallString(env, gAndroidHostActivity, gAndroidHostGetOsRelease, false);
    }

}

namespace jasperengine::androidhost {

bool setup(JNIEnv* env, jobject activity) {
    if (!env || !activity) return false;
    if (env->GetJavaVM(&gAndroidHostVm) != JNI_OK || !gAndroidHostVm) return false;

    gAndroidHostActivity = env->NewGlobalRef(activity);
    if (!gAndroidHostActivity || androidHostClearException(env)) return false;

    // JasperPlatform through the activity's class loader (the host thread only sees the
    // system classes through FindClass), as NativeEngine::setupPlatformJNI does.
    jclass platformClass = nullptr;
    {
        jclass activityClass = env->GetObjectClass(activity);
        jmethodID getClassLoader = activityClass
            ? env->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;") : nullptr;
        jobject loader = getClassLoader ? env->CallObjectMethod(activity, getClassLoader) : nullptr;
        if (loader && !androidHostClearException(env)) {
            jclass loaderClass = env->GetObjectClass(loader);
            jmethodID loadClass = loaderClass
                ? env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;") : nullptr;
            jstring name = env->NewStringUTF("com.jaspergameengine.jasperengine.JasperPlatform");
            platformClass = loadClass && name
                ? static_cast<jclass>(env->CallObjectMethod(loader, loadClass, name)) : nullptr;
            if (name) env->DeleteLocalRef(name);
            if (loaderClass) env->DeleteLocalRef(loaderClass);
        }
        if (loader) env->DeleteLocalRef(loader);
        if (activityClass) env->DeleteLocalRef(activityClass);
        androidHostClearException(env);
    }
    if (!platformClass) return false;
    gAndroidHostPlatformClass = static_cast<jclass>(env->NewGlobalRef(platformClass));
    env->DeleteLocalRef(platformClass);
    if (!gAndroidHostPlatformClass || androidHostClearException(env)) return false;

    auto staticMethod = [&](const char* name, const char* signature) {
        jmethodID id = env->GetStaticMethodID(gAndroidHostPlatformClass, name, signature);
        androidHostClearException(env);
        return id;
    };
    auto withActivity = [&](const char* name, const char* rest) {
        return staticMethod(name, (std::string("(Landroid/app/Activity;") + rest).c_str());
    };

    gAndroidHostOpenUrl = withActivity("openURL", "Ljava/lang/String;)Z");
    gAndroidHostGetLocales = staticMethod("getPreferredLocales", "()[Ljava/lang/String;");
    gAndroidHostGetRegion = staticMethod("getRegion", "()Ljava/lang/String;");
    gAndroidHostGetOsRelease = staticMethod("getOsRelease", "()Ljava/lang/String;");
    gAndroidHostGetDeviceModel = staticMethod("getDeviceModel", "()Ljava/lang/String;");
    gAndroidHostGetMemoryMiB = withActivity("getSystemMemorySize", ")I");
    gAndroidHostGetReachability = withActivity("getInternetReachability", ")I");
    gAndroidHostGetScreenDpi = withActivity("getScreenDpi", ")I");
    gAndroidHostGetRefreshRate = withActivity("getRefreshRate", ")F");

    // The editor activity's own methods: clipboard, and the keep-screen-on window flag
    // (set on the UI thread by the Java side). Missing ones only lose that service.
    {
        jclass activityClass = env->GetObjectClass(activity);
        if (activityClass) {
            gAndroidHostSetKeepScreenOn = env->GetMethodID(
                activityClass, "setKeepScreenOnNative", "(Z)V");
            androidHostClearException(env);
            gAndroidHostSetClipboardText = env->GetMethodID(
                activityClass, "setClipboardText", "(Ljava/lang/String;)V");
            androidHostClearException(env);
            gAndroidHostGetClipboardText = env->GetMethodID(
                activityClass, "getClipboardText", "()Ljava/lang/String;");
            androidHostClearException(env);
            env->DeleteLocalRef(activityClass);
        }
    }
    return gAndroidHostOpenUrl != nullptr;
}

bool setClipboardText(const std::string& text) {
    AndroidHostScopedJniEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env || !gAndroidHostActivity || !gAndroidHostSetClipboardText) return false;
    jstring value = env->NewStringUTF(text.c_str());
    if (!value) {
        androidHostClearException(env);
        return false;
    }
    env->CallVoidMethod(gAndroidHostActivity, gAndroidHostSetClipboardText, value);
    env->DeleteLocalRef(value);
    return !androidHostClearException(env);
}

std::string getClipboardText() {
    AndroidHostScopedJniEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env || !gAndroidHostActivity || !gAndroidHostGetClipboardText) return std::string();
    auto* value = static_cast<jstring>(env->CallObjectMethod(gAndroidHostActivity, gAndroidHostGetClipboardText));
    if (androidHostClearException(env) || !value) return std::string();
    const char* utf = env->GetStringUTFChars(value, nullptr);
    std::string result = utf ? utf : "";
    if (utf) env->ReleaseStringUTFChars(value, utf);
    env->DeleteLocalRef(value);
    return result;
}

} // namespace jasperengine::androidhost

namespace jasperengine::HostServices {

bool openURL(const std::string& url) {
    AndroidHostScopedJniEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env || !gAndroidHostActivity || !gAndroidHostOpenUrl) return false;
    jstring value = env->NewStringUTF(url.c_str());
    if (!value) {
        androidHostClearException(env);
        return false;
    }
    const jboolean opened = env->CallStaticBooleanMethod(
        gAndroidHostPlatformClass, gAndroidHostOpenUrl, gAndroidHostActivity, value);
    env->DeleteLocalRef(value);
    if (androidHostClearException(env)) return false;
    return opened == JNI_TRUE;
}

std::vector<std::string> preferredLocales() {
    AndroidHostScopedJniEnv scoped;
    JNIEnv* env = scoped.get();
    std::vector<std::string> locales;
    if (!env || !gAndroidHostGetLocales) return locales;
    auto* tags = static_cast<jobjectArray>(
        env->CallStaticObjectMethod(gAndroidHostPlatformClass, gAndroidHostGetLocales));
    if (androidHostClearException(env) || !tags) return locales;
    const jsize count = env->GetArrayLength(tags);
    for (jsize i = 0; i < count; ++i) {
        auto* tag = static_cast<jstring>(env->GetObjectArrayElement(tags, i));
        if (!tag) continue;
        const char* utf = env->GetStringUTFChars(tag, nullptr);
        if (utf) {
            locales.emplace_back(utf);
            env->ReleaseStringUTFChars(tag, utf);
        }
        env->DeleteLocalRef(tag);
    }
    env->DeleteLocalRef(tags);
    return locales;
}

std::string regionOverride() {
    AndroidHostScopedJniEnv scoped;
    return androidHostCallString(scoped.get(), gAndroidHostActivity, gAndroidHostGetRegion, false);
}

std::string operatingSystem() {
    AndroidHostScopedJniEnv scoped;
    const std::string release = androidHostOsRelease(scoped.get());
    return release.empty() ? std::string("Android") : "Android " + release;
}

std::string operatingSystemVersion() {
    AndroidHostScopedJniEnv scoped;
    return androidHostOsRelease(scoped.get());
}

std::string deviceModel() {
    AndroidHostScopedJniEnv scoped;
    std::string model = androidHostCallString(
        scoped.get(), gAndroidHostActivity, gAndroidHostGetDeviceModel, false);
    return model.empty() ? std::string("Android") : model;
}

int systemMemoryMiB() {
    AndroidHostScopedJniEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env || !gAndroidHostActivity || !gAndroidHostGetMemoryMiB) return 0;
    const jint size = env->CallStaticIntMethod(
        gAndroidHostPlatformClass, gAndroidHostGetMemoryMiB, gAndroidHostActivity);
    if (androidHostClearException(env)) return 0;
    return static_cast<int>(size);
}

NetworkReachability internetReachability() {
    AndroidHostScopedJniEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env || !gAndroidHostActivity || !gAndroidHostGetReachability) return NetworkReachability::NotReachable;
    const jint reachability = env->CallStaticIntMethod(
        gAndroidHostPlatformClass, gAndroidHostGetReachability, gAndroidHostActivity);
    androidHostClearException(env);
    if (reachability == 1) return NetworkReachability::ReachableViaCarrierDataNetwork;
    if (reachability == 2) return NetworkReachability::ReachableViaLocalAreaNetwork;
    return NetworkReachability::NotReachable;
}

float screenDpi() {
    AndroidHostScopedJniEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env || !gAndroidHostActivity || !gAndroidHostGetScreenDpi) return 0.0f;
    const jint dpi = env->CallStaticIntMethod(
        gAndroidHostPlatformClass, gAndroidHostGetScreenDpi, gAndroidHostActivity);
    if (androidHostClearException(env)) return 0.0f;
    return static_cast<float>(dpi);
}

float refreshRate() {
    AndroidHostScopedJniEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env || !gAndroidHostActivity || !gAndroidHostGetRefreshRate) return 60.0f;
    const jfloat rate = env->CallStaticFloatMethod(
        gAndroidHostPlatformClass, gAndroidHostGetRefreshRate, gAndroidHostActivity);
    if (androidHostClearException(env) || rate <= 0.0f) return 60.0f;
    return rate;
}

void setKeepScreenOn(bool keepOn) {
    AndroidHostScopedJniEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env || !gAndroidHostActivity || !gAndroidHostSetKeepScreenOn) return;
    env->CallVoidMethod(gAndroidHostActivity, gAndroidHostSetKeepScreenOn,
                        keepOn ? JNI_TRUE : JNI_FALSE);
    androidHostClearException(env);
}

} // namespace jasperengine::HostServices
