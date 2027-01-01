// Talks to ForgeActivity: opens the system file manager and collects the chosen picture.
#include <jni.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <android/native_activity.h>

extern ANativeActivity *forge_activity;
char *forge_image64;      // read by http.c, only on the UI thread

static JNIEnv *env_of(void) {
    if (forge_activity == NULL) return NULL;
    JNIEnv *env = NULL;
    JavaVM *vm = forge_activity->vm;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK &&
        (*vm)->AttachCurrentThread(vm, &env, NULL) != JNI_OK) return NULL;
    return env;
}

int32_t forge_pick_start(void) {
    JNIEnv *env = env_of();
    if (env == NULL) return 0;
    jclass cls = (*env)->GetObjectClass(env, forge_activity->clazz);
    jmethodID pick = (*env)->GetMethodID(env, cls, "pick", "()V");
    if (pick) (*env)->CallVoidMethod(env, forge_activity->clazz, pick);
    int ok = !(*env)->ExceptionCheck(env);
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, cls);
    return ok;
}

static const char *field(JNIEnv *env, jclass cls, const char *name, jstring *text) {
    jfieldID id = (*env)->GetFieldID(env, cls, name, "Ljava/lang/String;");
    *text = (jstring)(*env)->GetObjectField(env, forge_activity->clazz, id);
    return *text ? (*env)->GetStringUTFChars(env, *text, NULL) : NULL;
}

// 0 waiting, 1 ready (name filled), 2 cancelled, 3 failed
int32_t forge_pick_poll(uint8_t *name, size_t cap) {
    JNIEnv *env = env_of();
    if (env == NULL || (*env)->PushLocalFrame(env, 8) != 0) return 3;
    jclass cls = (*env)->GetObjectClass(env, forge_activity->clazz);
    int state = (*env)->GetIntField(env, forge_activity->clazz, (*env)->GetFieldID(env, cls, "pickState", "I"));
    if (state == 1) {
        jstring data, title;
        const char *image = field(env, cls, "image64", &data);
        const char *label = field(env, cls, "pickName", &title);
        free(forge_image64);
        forge_image64 = image ? strdup(image) : NULL;
        if (label && cap) {
            size_t n = strlen(label);
            if (n >= cap) n = cap - 1;
            while (n && ((unsigned char)label[n] & 0xC0) == 0x80) n--;
            memcpy(name, label, n);
            name[n] = 0;
        }
        if (image) (*env)->ReleaseStringUTFChars(env, data, image);
        if (label) (*env)->ReleaseStringUTFChars(env, title, label);
        if (!forge_image64) state = 3;
    }
    (*env)->PopLocalFrame(env, NULL);
    return state;
}
