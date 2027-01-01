// Takes a picture from the phone's gallery (MediaStore) and keeps it as a base64 JPEG for the next request.
#include <jni.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <android/native_activity.h>

extern ANativeActivity *forge_activity;
char *forge_image64;      // read by http.c, only on the UI thread

#define ID(cls, name, sig) (*env)->GetMethodID(env, cls, name, sig)
#define CLS(obj) (*env)->GetObjectClass(env, obj)
#define STR(s) (*env)->NewStringUTF(env, s)
#define OK(x) ((x) && !(*env)->ExceptionCheck(env))

static jint sdk(JNIEnv *env) {
    jclass v = (*env)->FindClass(env, "android/os/Build$VERSION");
    return (*env)->GetStaticIntField(env, v, (*env)->GetStaticFieldID(env, v, "SDK_INT", "I"));
}

// returns 1 = loaded, 2 = asked for permission, 3 = no such picture, 0 = error
static int load(JNIEnv *env, jint index, uint8_t *name, size_t cap) {
    jobject activity = forge_activity->clazz;
    jclass ac = CLS(activity);
    const char *permission = sdk(env) >= 33 ? "android.permission.READ_MEDIA_IMAGES"
                                            : "android.permission.READ_EXTERNAL_STORAGE";
    jstring wanted = STR(permission);
    if ((*env)->CallIntMethod(env, activity, ID(ac, "checkSelfPermission", "(Ljava/lang/String;)I"), wanted) != 0) {
        jobjectArray list = (*env)->NewObjectArray(env, 1, (*env)->FindClass(env, "java/lang/String"), wanted);
        (*env)->CallVoidMethod(env, activity, ID(ac, "requestPermissions", "([Ljava/lang/String;I)V"), list, 1);
        return 2;
    }
    jclass media = (*env)->FindClass(env, "android/provider/MediaStore$Images$Media");
    jobject base = (*env)->GetStaticObjectField(env, media,
        (*env)->GetStaticFieldID(env, media, "EXTERNAL_CONTENT_URI", "Landroid/net/Uri;"));
    jobject resolver = (*env)->CallObjectMethod(env, activity, ID(ac, "getContentResolver", "()Landroid/content/ContentResolver;"));
    if (!OK(resolver)) return 0;
    jclass rc = CLS(resolver);
    jclass sc = (*env)->FindClass(env, "java/lang/String");
    jobjectArray columns = (*env)->NewObjectArray(env, 2, sc, NULL);
    (*env)->SetObjectArrayElement(env, columns, 0, STR("_id"));
    (*env)->SetObjectArrayElement(env, columns, 1, STR("_display_name"));
    jobject cursor = (*env)->CallObjectMethod(env, resolver,
        ID(rc, "query", "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;"),
        base, columns, NULL, NULL, STR("date_added DESC"));
    if (!OK(cursor)) return 0;
    jclass cc = CLS(cursor);
    if (!(*env)->CallBooleanMethod(env, cursor, ID(cc, "moveToPosition", "(I)Z"), index)) return 3;
    jlong id = (*env)->CallLongMethod(env, cursor, ID(cc, "getLong", "(I)J"), 0);
    jstring title = (jstring)(*env)->CallObjectMethod(env, cursor, ID(cc, "getString", "(I)Ljava/lang/String;"), 1);
    if (title && cap) {
        const char *utf = (*env)->GetStringUTFChars(env, title, NULL);
        size_t n = strlen(utf);
        if (n >= cap) n = cap - 1;
        while (n && ((unsigned char)utf[n] & 0xC0) == 0x80) n--;   // not inside a letter
        memcpy(name, utf, n);
        name[n] = 0;
        (*env)->ReleaseStringUTFChars(env, title, utf);
    }
    (*env)->CallVoidMethod(env, cursor, ID(cc, "close", "()V"));

    jclass uris = (*env)->FindClass(env, "android/content/ContentUris");
    jobject uri = (*env)->CallStaticObjectMethod(env, uris,
        (*env)->GetStaticMethodID(env, uris, "withAppendedId", "(Landroid/net/Uri;J)Landroid/net/Uri;"), base, id);
    jmethodID open = ID(rc, "openInputStream", "(Landroid/net/Uri;)Ljava/io/InputStream;");
    jclass factory = (*env)->FindClass(env, "android/graphics/BitmapFactory");
    jclass options_class = (*env)->FindClass(env, "android/graphics/BitmapFactory$Options");
    jobject options = (*env)->NewObject(env, options_class, ID(options_class, "<init>", "()V"));
    jfieldID bounds = (*env)->GetFieldID(env, options_class, "inJustDecodeBounds", "Z");
    jmethodID decode = (*env)->GetStaticMethodID(env, factory, "decodeStream",
        "(Ljava/io/InputStream;Landroid/graphics/Rect;Landroid/graphics/BitmapFactory$Options;)Landroid/graphics/Bitmap;");

    // first pass reads the size, second pass decodes scaled down to at most 1536 px
    (*env)->SetBooleanField(env, options, bounds, JNI_TRUE);
    jobject stream = (*env)->CallObjectMethod(env, resolver, open, uri);
    if (!OK(stream)) return 0;
    (*env)->CallStaticObjectMethod(env, factory, decode, stream, NULL, options);
    int w = (*env)->GetIntField(env, options, (*env)->GetFieldID(env, options_class, "outWidth", "I"));
    int h = (*env)->GetIntField(env, options, (*env)->GetFieldID(env, options_class, "outHeight", "I"));
    int sample = 1;
    while ((w > h ? w : h) / sample > 1536) sample *= 2;
    (*env)->SetBooleanField(env, options, bounds, JNI_FALSE);
    (*env)->SetIntField(env, options, (*env)->GetFieldID(env, options_class, "inSampleSize", "I"), sample);
    stream = (*env)->CallObjectMethod(env, resolver, open, uri);
    if (!OK(stream)) return 0;
    jobject bitmap = (*env)->CallStaticObjectMethod(env, factory, decode, stream, NULL, options);
    if (!OK(bitmap)) return 0;

    jclass out_class = (*env)->FindClass(env, "java/io/ByteArrayOutputStream");
    jobject out = (*env)->NewObject(env, out_class, ID(out_class, "<init>", "()V"));
    jclass format = (*env)->FindClass(env, "android/graphics/Bitmap$CompressFormat");
    jobject jpeg = (*env)->GetStaticObjectField(env, format,
        (*env)->GetStaticFieldID(env, format, "JPEG", "Landroid/graphics/Bitmap$CompressFormat;"));
    (*env)->CallBooleanMethod(env, bitmap, ID(CLS(bitmap), "compress",
        "(Landroid/graphics/Bitmap$CompressFormat;ILjava/io/OutputStream;)Z"), jpeg, 88, out);
    jbyteArray bytes = (jbyteArray)(*env)->CallObjectMethod(env, out, ID(out_class, "toByteArray", "()[B"));
    if (!OK(bytes)) return 0;

    jclass b64 = (*env)->FindClass(env, "android/util/Base64");
    jstring text = (jstring)(*env)->CallStaticObjectMethod(env, b64,
        (*env)->GetStaticMethodID(env, b64, "encodeToString", "([BI)Ljava/lang/String;"), bytes, 2 /* NO_WRAP */);
    if (!OK(text)) return 0;
    const char *utf = (*env)->GetStringUTFChars(env, text, NULL);
    free(forge_image64);
    forge_image64 = strdup(utf);
    (*env)->ReleaseStringUTFChars(env, text, utf);
    return forge_image64 != NULL;
}

int32_t forge_image_load(uint32_t index, uint8_t *name, size_t cap) {
    if (forge_activity == NULL) return 0;
    JavaVM *vm = forge_activity->vm;
    JNIEnv *env = NULL;
    int attached = 0;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) {
        if ((*vm)->AttachCurrentThread(vm, &env, NULL) != JNI_OK) return 0;
        attached = 1;
    }
    int result = 0;
    if ((*env)->PushLocalFrame(env, 64) == 0) {
        result = load(env, (jint)index, name, cap);
        if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); result = 0; }
        (*env)->PopLocalFrame(env, NULL);
    }
    if (attached) (*vm)->DetachCurrentThread(vm);
    return result;
}
