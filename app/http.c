// HTTPS GET through Android's own HttpsURLConnection (system DNS and certificates), on a background thread.
#include <jni.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <android/native_activity.h>

extern ANativeActivity *forge_activity;
extern char *forge_image64;

#define MAX_BODY (4u * 1024u * 1024u)

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int busy, done;
static uint32_t status;          // HTTP status, or 1 when the request never got an answer
static uint8_t *body;
static size_t body_len;

typedef struct { JavaVM *vm; char *url; char *headers; char *post; } Job;   // post == NULL means GET

static void store(uint32_t code, const uint8_t *data, size_t len) {
    pthread_mutex_lock(&lock);
    free(body);
    body = len ? malloc(len) : NULL;
    body_len = body ? len : 0;
    if (body) memcpy(body, data, len);
    status = code;
    done = 1;
    busy = 0;
    pthread_mutex_unlock(&lock);
}

static int failed(JNIEnv *env) {
    if (!(*env)->ExceptionCheck(env)) return 0;
    jthrowable error = (*env)->ExceptionOccurred(env);
    (*env)->ExceptionClear(env);
    jclass cls = (*env)->GetObjectClass(env, error);
    jmethodID to_string = (*env)->GetMethodID(env, cls, "toString", "()Ljava/lang/String;");
    jstring text = (jstring)(*env)->CallObjectMethod(env, error, to_string);
    const char *utf = text ? (*env)->GetStringUTFChars(env, text, NULL) : NULL;
    if (utf) {
        store(1, (const uint8_t *)utf, strlen(utf));
        (*env)->ReleaseStringUTFChars(env, text, utf);
    } else {
        (*env)->ExceptionClear(env);
        store(1, NULL, 0);
    }
    return 1;
}

static void request(JNIEnv *env, Job *job) {
    jclass url_class = (*env)->FindClass(env, "java/net/URL");
    jmethodID url_new = (*env)->GetMethodID(env, url_class, "<init>", "(Ljava/lang/String;)V");
    jobject url = (*env)->NewObject(env, url_class, url_new, (*env)->NewStringUTF(env, job->url));
    if (failed(env)) return;
    jmethodID open = (*env)->GetMethodID(env, url_class, "openConnection", "()Ljava/net/URLConnection;");
    jobject connection = (*env)->CallObjectMethod(env, url, open);
    if (failed(env)) return;
    jclass http = (*env)->FindClass(env, "java/net/HttpURLConnection");
    // no redirects: they could carry the key to another host
    (*env)->CallVoidMethod(env, connection, (*env)->GetMethodID(env, http, "setInstanceFollowRedirects", "(Z)V"), JNI_FALSE);
    (*env)->CallVoidMethod(env, connection, (*env)->GetMethodID(env, http, "setConnectTimeout", "(I)V"), 20000);
    (*env)->CallVoidMethod(env, connection, (*env)->GetMethodID(env, http, "setReadTimeout", "(I)V"), 180000);
    jmethodID set = (*env)->GetMethodID(env, http, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V");
    char *save = NULL;
    for (char *line = strtok_r(job->headers, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *colon = strstr(line, ": ");
        if (!colon) continue;
        *colon = 0;
        (*env)->CallVoidMethod(env, connection, set, (*env)->NewStringUTF(env, line), (*env)->NewStringUTF(env, colon + 2));
        if (failed(env)) return;
    }
    if (job->post) {
        (*env)->CallVoidMethod(env, connection, (*env)->GetMethodID(env, http, "setDoOutput", "(Z)V"), JNI_TRUE);
        jobject sink = (*env)->CallObjectMethod(env, connection, (*env)->GetMethodID(env, http, "getOutputStream", "()Ljava/io/OutputStream;"));
        if (failed(env)) return;
        size_t size = strlen(job->post);
        jbyteArray bytes = (*env)->NewByteArray(env, (jsize)size);
        if (failed(env)) return;
        (*env)->SetByteArrayRegion(env, bytes, 0, (jsize)size, (const jbyte *)job->post);
        jclass output = (*env)->FindClass(env, "java/io/OutputStream");
        (*env)->CallVoidMethod(env, sink, (*env)->GetMethodID(env, output, "write", "([B)V"), bytes);
        if (failed(env)) return;
        (*env)->CallVoidMethod(env, sink, (*env)->GetMethodID(env, output, "close", "()V"));
        if (failed(env)) return;
    }
    jint code = (*env)->CallIntMethod(env, connection, (*env)->GetMethodID(env, http, "getResponseCode", "()I"));
    if (failed(env)) return;
    const char *source = code < 400 ? "getInputStream" : "getErrorStream";
    jobject stream = (*env)->CallObjectMethod(env, connection, (*env)->GetMethodID(env, http, source, "()Ljava/io/InputStream;"));
    if (failed(env)) return;
    uint8_t *data = malloc(MAX_BODY);
    size_t len = 0;
    if (data && stream) {
        jclass input = (*env)->FindClass(env, "java/io/InputStream");
        jmethodID read = (*env)->GetMethodID(env, input, "read", "([B)I");
        jbyteArray chunk = (*env)->NewByteArray(env, 16384);
        for (;;) {
            jint n = (*env)->CallIntMethod(env, stream, read, chunk);
            if (failed(env)) { free(data); return; }
            if (n <= 0 || len + (size_t)n > MAX_BODY) break;
            (*env)->GetByteArrayRegion(env, chunk, 0, n, (jbyte *)(data + len));
            len += (size_t)n;
        }
        (*env)->CallVoidMethod(env, stream, (*env)->GetMethodID(env, input, "close", "()V"));
        (*env)->ExceptionClear(env);
    }
    store((uint32_t)code, data, data ? len : 0);
    free(data);
}

static void *run(void *arg) {
    Job *job = arg;
    JNIEnv *env = NULL;
    if ((*job->vm)->AttachCurrentThread(job->vm, &env, NULL) == JNI_OK) {
        request(env, job);
        (*job->vm)->DetachCurrentThread(job->vm);
    } else {
        store(1, NULL, 0);
    }
    free(job->url);
    free(job->headers);
    free(job->post);
    free(job);
    return NULL;
}

// The body template has @IMG@ where the picture goes.
static char *with_image(const char *body) {
    const char *mark = strstr(body, "@IMG@");
    if (!mark || !forge_image64) return NULL;
    size_t head = (size_t)(mark - body), image = strlen(forge_image64), tail = strlen(mark + 5);
    char *full = malloc(head + image + tail + 1);
    if (!full) return NULL;
    memcpy(full, body, head);
    memcpy(full + head, forge_image64, image);
    memcpy(full + head + image, mark + 5, tail + 1);
    return full;
}

// Starts one request. headers is "Name: value" lines; an empty body means GET. Returns 1 if it started.
int32_t forge_http_start(const uint8_t *url, size_t url_len, const uint8_t *headers, size_t headers_len,
                         const uint8_t *post, size_t post_len) {
    if (forge_activity == NULL) return 0;
    pthread_mutex_lock(&lock);
    int was = busy;
    if (!was) { busy = 1; done = 0; }
    pthread_mutex_unlock(&lock);
    if (was) return 0;
    Job *job = calloc(1, sizeof *job);
    if (job) {
        job->vm = forge_activity->vm;
        job->url = strndup((const char *)url, url_len);
        job->headers = strndup((const char *)headers, headers_len);
        if (post_len) {
            char *body_template = strndup((const char *)post, post_len);
            if (body_template) job->post = with_image(body_template);
            free(body_template);
        }
        pthread_t thread;
        if ((!post_len || job->post) && job->url && job->headers && pthread_create(&thread, NULL, run, job) == 0) {
            pthread_detach(thread);
            return 1;
        }
        free(job->url);
        free(job->headers);
        free(job->post);
        free(job);
    }
    store(1, NULL, 0);
    return 1;
}

// 0 while waiting, else (status << 32) | body length.
uint64_t forge_http_poll(void) {
    pthread_mutex_lock(&lock);
    uint64_t result = done ? ((uint64_t)status << 32) | (uint64_t)body_len : 0;
    pthread_mutex_unlock(&lock);
    return result;
}

uint64_t forge_http_read(uint8_t *out, size_t cap) {
    pthread_mutex_lock(&lock);
    size_t n = body_len < cap ? body_len : cap;
    if (n) memcpy(out, body, n);
    pthread_mutex_unlock(&lock);
    return n;
}
