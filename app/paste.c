// Clipboard reading. NativeActivity has no paste of its own, and Blood cannot reach Android's Java API directly.
#include <jni.h>
#include <stddef.h>
#include <stdint.h>
#include <android/native_activity.h>

ANativeActivity *forge_activity;

// Copies the printable ASCII of the clipboard text into out (an API key has nothing else). Returns the length.
uint64_t forge_clipboard(uint8_t *out, size_t cap) {
    if (forge_activity == NULL || out == NULL) return 0;
    JavaVM *vm = forge_activity->vm;
    JNIEnv *env = NULL;
    int attached = 0;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) {
        if ((*vm)->AttachCurrentThread(vm, &env, NULL) != JNI_OK) return 0;
        attached = 1;
    }
    uint64_t n = 0;
    if ((*env)->PushLocalFrame(env, 16) == 0) {
        jobject activity = forge_activity->clazz;
        jclass ac = (*env)->GetObjectClass(env, activity);
        jmethodID service = (*env)->GetMethodID(env, ac, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
        jstring name = (*env)->NewStringUTF(env, "clipboard");
        jobject manager = (*env)->CallObjectMethod(env, activity, service, name);
        jobject clip = NULL;
        if (manager != NULL && !(*env)->ExceptionCheck(env)) {
            jclass mc = (*env)->GetObjectClass(env, manager);
            jmethodID primary = (*env)->GetMethodID(env, mc, "getPrimaryClip", "()Landroid/content/ClipData;");
            clip = (*env)->CallObjectMethod(env, manager, primary);
        }
        if (clip != NULL && !(*env)->ExceptionCheck(env)) {
            jclass cc = (*env)->GetObjectClass(env, clip);
            jmethodID at = (*env)->GetMethodID(env, cc, "getItemAt", "(I)Landroid/content/ClipData$Item;");
            jobject item = (*env)->CallObjectMethod(env, clip, at, 0);
            if (item != NULL) {
                jclass ic = (*env)->GetObjectClass(env, item);
                jmethodID coerce = (*env)->GetMethodID(env, ic, "coerceToText", "(Landroid/content/Context;)Ljava/lang/CharSequence;");
                jobject chars = (*env)->CallObjectMethod(env, item, coerce, activity);
                if (chars != NULL && !(*env)->ExceptionCheck(env)) {
                    jclass sc = (*env)->GetObjectClass(env, chars);
                    jmethodID str = (*env)->GetMethodID(env, sc, "toString", "()Ljava/lang/String;");
                    jstring text = (jstring)(*env)->CallObjectMethod(env, chars, str);
                    const char *utf = text ? (*env)->GetStringUTFChars(env, text, NULL) : NULL;
                    if (utf != NULL) {
                        for (const char *p = utf; *p && n < cap; p++)
                            if (*p > 32 && *p < 127) out[n++] = (uint8_t)*p;
                        (*env)->ReleaseStringUTFChars(env, text, utf);
                    }
                }
            }
        }
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        (*env)->PopLocalFrame(env, NULL);
    }
    if (attached) (*vm)->DetachCurrentThread(vm);
    return n;
}
