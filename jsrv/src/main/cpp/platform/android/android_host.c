#include "platform/android/android_host.h"

#include <android/log.h>
#include <stdlib.h>
#include <string.h>

#define TAG "jsrv"

/* ------------------------------------------------------------------ */

JNIEnv* android_host_env(android_host* h, int* out_needs_detach) {
    JNIEnv* env = NULL;
    *out_needs_detach = 0;
    jint r = (*h->vm)->GetEnv(h->vm, (void**)&env, JNI_VERSION_1_6);
    if (r == JNI_OK) return env;
    if (r == JNI_EDETACHED) {
        if ((*h->vm)->AttachCurrentThread(h->vm, &env, NULL) == JNI_OK) {
            *out_needs_detach = 1;
            return env;
        }
    }
    return NULL;
}

#define WITH_ENV(h, env_var)                                    \
    int needs_detach__ = 0;                                     \
    JNIEnv* env_var = android_host_env((h), &needs_detach__);   \
    if (!env_var) return

#define WITH_ENV_V(h, env_var, retval)                          \
    int needs_detach__ = 0;                                     \
    JNIEnv* env_var = android_host_env((h), &needs_detach__);   \
    if (!env_var) return (retval)

#define END_ENV(h)                                              \
    do { if (needs_detach__) (*(h)->vm)->DetachCurrentThread((h)->vm); } while (0)

static jstring new_jstring(JNIEnv* env, jsrv_str s) {
    if (!s.ptr) return (*env)->NewStringUTF(env, "");
    char stack[512];
    char* buf = s.len < sizeof(stack) ? stack : (char*)malloc(s.len + 1);
    if (!buf) return (*env)->NewStringUTF(env, "");
    memcpy(buf, s.ptr, s.len);
    buf[s.len] = '\0';
    jstring out = (*env)->NewStringUTF(env, buf);
    if (buf != stack) free(buf);
    return out;
}

/* ------------------------------------------------------------------ */
/* Host callbacks                                                      */
/* ------------------------------------------------------------------ */

static void host_log(void* user, jsrv_log_level level, const char* tag,
                     const char* msg) {
    (void)user;
    __android_log_write((int)level, tag ? tag : TAG, msg ? msg : "");
}

static void host_invalidate(void* user) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    (*env)->CallVoidMethod(env, h->peer, h->m_invalidate);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    END_ENV(h);
}

static void host_http_request(void* user, uint64_t req_id, jsrv_str url,
                              jsrv_str method, const char* headers,
                              const uint8_t* body, size_t body_len) {
    android_host* h = (android_host*)user;
    (void)headers;
    WITH_ENV(h, env);

    jstring jurl = new_jstring(env, url);
    jstring jmethod = new_jstring(env, method);
    jbyteArray jbody = NULL;
    if (body && body_len) {
        jbody = (*env)->NewByteArray(env, (jsize)body_len);
        if (jbody) (*env)->SetByteArrayRegion(env, jbody, 0, (jsize)body_len,
                                              (const jbyte*)body);
    }

    (*env)->CallVoidMethod(env, h->peer, h->m_http_request, (jlong)req_id,
                           jurl, jmethod, jbody);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);

    (*env)->DeleteLocalRef(env, jurl);
    (*env)->DeleteLocalRef(env, jmethod);
    if (jbody) (*env)->DeleteLocalRef(env, jbody);
    END_ENV(h);
}

static void host_http_cancel(void* user, uint64_t req_id) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    (*env)->CallVoidMethod(env, h->peer, h->m_http_cancel, (jlong)req_id);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    END_ENV(h);
}

static uint32_t host_resolve_font(void* user, const jsrv_font_spec* spec) {
    android_host* h = (android_host*)user;
    WITH_ENV_V(h, env, 0);
    jstring family = new_jstring(env, spec->family);
    jint id = (*env)->CallIntMethod(env, h->peer, h->m_resolve_font, family,
                                    (jfloat)spec->size_px, (jint)spec->weight,
                                    (jboolean)(spec->italic != 0));
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); id = 0; }
    (*env)->DeleteLocalRef(env, family);
    END_ENV(h);
    return (uint32_t)id;
}

static void host_measure_text(void* user, uint32_t font_id, jsrv_str text,
                              jsrv_text_metrics* out) {
    android_host* h = (android_host*)user;
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);

    WITH_ENV(h, env);
    jstring jtext = new_jstring(env, text);
    (*env)->CallVoidMethod(env, h->peer, h->m_measure_text, (jint)font_id, jtext,
                           h->measure_out);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);

    jfloat vals[4] = {0, 0, 0, 0};
    (*env)->GetFloatArrayRegion(env, h->measure_out, 0, 4, vals);
    out->width       = vals[0];
    out->ascent      = vals[1];
    out->descent     = vals[2];
    out->line_height = vals[3];

    (*env)->DeleteLocalRef(env, jtext);
    END_ENV(h);
}

static uint32_t host_break_text(void* user, uint32_t font_id, jsrv_str text,
                                float max_width, float* out_measured) {
    android_host* h = (android_host*)user;
    if (out_measured) *out_measured = 0.f;

    WITH_ENV_V(h, env, 0);
    jstring jtext = new_jstring(env, text);
    jint fits = (*env)->CallIntMethod(env, h->peer, h->m_break_text, (jint)font_id,
                                      jtext, (jfloat)max_width, h->measure_out);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); fits = 0; }

    if (out_measured) {
        jfloat w = 0.f;
        (*env)->GetFloatArrayRegion(env, h->measure_out, 0, 1, &w);
        *out_measured = w;
    }
    (*env)->DeleteLocalRef(env, jtext);
    END_ENV(h);
    return (uint32_t)(fits < 0 ? 0 : fits);
}

static void host_module_call(void* user, uint64_t call_id, jsrv_str module,
                             jsrv_str method, jsrv_str args_json) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    jstring jm = new_jstring(env, module);
    jstring jf = new_jstring(env, method);
    jstring ja = new_jstring(env, args_json);
    (*env)->CallVoidMethod(env, h->peer, h->m_module_call, (jlong)call_id, jm, jf, ja);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, jm);
    (*env)->DeleteLocalRef(env, jf);
    (*env)->DeleteLocalRef(env, ja);
    END_ENV(h);
}

static void host_image_request(void* user, uint32_t image_id, jsrv_str url) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    jstring ju = new_jstring(env, url);
    (*env)->CallVoidMethod(env, h->peer, h->m_image_request, (jint)image_id, ju);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, ju);
    END_ENV(h);
}

static void host_image_release(void* user, uint32_t image_id) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    (*env)->CallVoidMethod(env, h->peer, h->m_image_release, (jint)image_id);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    END_ENV(h);
}

static uint32_t host_native_view_create(void* user, jsrv_str type, jsrv_str props) {
    android_host* h = (android_host*)user;
    WITH_ENV_V(h, env, 0);
    jstring jt = new_jstring(env, type);
    jstring jp = new_jstring(env, props);
    jint id = (*env)->CallIntMethod(env, h->peer, h->m_native_view_create, jt, jp);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); id = 0; }
    (*env)->DeleteLocalRef(env, jt);
    (*env)->DeleteLocalRef(env, jp);
    END_ENV(h);
    return (uint32_t)id;
}

static void host_native_view_update(void* user, uint32_t id, jsrv_str props) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    jstring jp = new_jstring(env, props);
    (*env)->CallVoidMethod(env, h->peer, h->m_native_view_update, (jint)id, jp);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, jp);
    END_ENV(h);
}

static void host_native_view_destroy(void* user, uint32_t id) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    (*env)->CallVoidMethod(env, h->peer, h->m_native_view_destroy, (jint)id);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    END_ENV(h);
}

static void host_storage_get(void* user, jsrv_str key, uint8_t** out, size_t* out_len) {
    android_host* h = (android_host*)user;
    *out = NULL;
    *out_len = 0;
    WITH_ENV(h, env);
    jstring jk = new_jstring(env, key);
    jbyteArray arr = (jbyteArray)(*env)->CallObjectMethod(env, h->peer, h->m_storage_get, jk);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); arr = NULL; }
    if (arr) {
        jsize n = (*env)->GetArrayLength(env, arr);
        uint8_t* buf = (uint8_t*)malloc((size_t)n + 1);
        if (buf) {
            (*env)->GetByteArrayRegion(env, arr, 0, n, (jbyte*)buf);
            buf[n] = 0;
            *out = buf;
            *out_len = (size_t)n;
        }
        (*env)->DeleteLocalRef(env, arr);
    }
    (*env)->DeleteLocalRef(env, jk);
    END_ENV(h);
}

static void host_storage_set(void* user, jsrv_str key, const uint8_t* data, size_t len) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    jstring jk = new_jstring(env, key);
    jsrv_str vs = {(const char*)data, len};
    jstring jv = new_jstring(env, vs);
    (*env)->CallVoidMethod(env, h->peer, h->m_storage_set, jk, jv);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, jk);
    (*env)->DeleteLocalRef(env, jv);
    END_ENV(h);
}

static void host_storage_remove(void* user, jsrv_str key) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    jstring jk = new_jstring(env, key);
    (*env)->CallVoidMethod(env, h->peer, h->m_storage_remove, jk);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, jk);
    END_ENV(h);
}

static void host_storage_clear(void* user) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    (*env)->CallVoidMethod(env, h->peer, h->m_storage_clear);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    END_ENV(h);
}

static uint32_t host_storage_keys(void* user, char* out_buf, uint32_t buf_size) {
    android_host* h = (android_host*)user;
    if (buf_size) out_buf[0] = 0;
    WITH_ENV_V(h, env, 0);
    jstring joined = (jstring)(*env)->CallObjectMethod(env, h->peer, h->m_storage_keys);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); joined = NULL; }

    uint32_t count = 0;
    if (joined) {
        const char* s = (*env)->GetStringUTFChars(env, joined, NULL);
        if (s) {
            /* Java hands back one newline-separated string; rewrite the
             * separators in place as NULs for the caller. */
            uint32_t w = 0;
            for (const char* p = s; *p && w + 1 < buf_size; p++) {
                if (*p == '\n') { out_buf[w++] = 0; count++; }
                else out_buf[w++] = *p;
            }
            if (w && out_buf[w - 1] != 0) { out_buf[w++] = 0; count++; }
            if (w < buf_size) out_buf[w] = 0;
            (*env)->ReleaseStringUTFChars(env, joined, s);
        }
        (*env)->DeleteLocalRef(env, joined);
    }
    END_ENV(h);
    return count;
}

static void host_ime_show(void* user, uint32_t input_type, jsrv_str current,
                          uint32_t sel_start, uint32_t sel_end) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    jstring jc = new_jstring(env, current);
    (*env)->CallVoidMethod(env, h->peer, h->m_ime_show, (jint)input_type, jc,
                           (jint)sel_start, (jint)sel_end);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, jc);
    END_ENV(h);
}

static void host_ime_hide(void* user) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    (*env)->CallVoidMethod(env, h->peer, h->m_ime_hide);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    END_ENV(h);
}

static void host_cache_get(void* user, jsrv_str key, uint8_t** out, size_t* out_len) {
    android_host* h = (android_host*)user;
    *out = NULL;
    *out_len = 0;
    WITH_ENV(h, env);
    jstring jk = new_jstring(env, key);
    jbyteArray arr = (jbyteArray)(*env)->CallObjectMethod(env, h->peer, h->m_cache_get, jk);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); arr = NULL; }
    if (arr) {
        jsize n = (*env)->GetArrayLength(env, arr);
        uint8_t* buf = (uint8_t*)malloc((size_t)n);
        if (buf) {
            (*env)->GetByteArrayRegion(env, arr, 0, n, (jbyte*)buf);
            *out = buf;
            *out_len = (size_t)n;
        }
        (*env)->DeleteLocalRef(env, arr);
    }
    (*env)->DeleteLocalRef(env, jk);
    END_ENV(h);
}

static void host_cache_put(void* user, jsrv_str key, const uint8_t* data, size_t len) {
    android_host* h = (android_host*)user;
    WITH_ENV(h, env);
    jstring jk = new_jstring(env, key);
    jbyteArray arr = (*env)->NewByteArray(env, (jsize)len);
    if (arr) {
        (*env)->SetByteArrayRegion(env, arr, 0, (jsize)len, (const jbyte*)data);
        (*env)->CallVoidMethod(env, h->peer, h->m_cache_put, jk, arr);
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        (*env)->DeleteLocalRef(env, arr);
    }
    (*env)->DeleteLocalRef(env, jk);
    END_ENV(h);
}

static void host_cache_free(void* user, uint8_t* data) {
    (void)user;
    free(data);
}

/* ------------------------------------------------------------------ */

android_host* android_host_create(JNIEnv* env, jobject peer) {
    android_host* h = (android_host*)calloc(1, sizeof(android_host));
    if (!h) return NULL;

    (*env)->GetJavaVM(env, &h->vm);
    h->peer = (*env)->NewGlobalRef(env, peer);

    jclass cls = (*env)->GetObjectClass(env, peer);
    h->m_invalidate  = (*env)->GetMethodID(env, cls, "nativeInvalidate", "()V");
    h->m_http_request = (*env)->GetMethodID(env, cls, "nativeHttpRequest",
        "(JLjava/lang/String;Ljava/lang/String;[B)V");
    h->m_http_cancel  = (*env)->GetMethodID(env, cls, "nativeHttpCancel", "(J)V");
    h->m_resolve_font = (*env)->GetMethodID(env, cls, "nativeResolveFont",
        "(Ljava/lang/String;FIZ)I");
    h->m_measure_text = (*env)->GetMethodID(env, cls, "nativeMeasureText",
        "(ILjava/lang/String;[F)V");
    h->m_break_text   = (*env)->GetMethodID(env, cls, "nativeBreakText",
        "(ILjava/lang/String;F[F)I");
    h->m_module_call  = (*env)->GetMethodID(env, cls, "nativeModuleCall",
        "(JLjava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
    h->m_image_request = (*env)->GetMethodID(env, cls, "nativeImageRequest",
        "(ILjava/lang/String;)V");
    h->m_image_release = (*env)->GetMethodID(env, cls, "nativeImageRelease", "(I)V");
    h->m_native_view_create = (*env)->GetMethodID(env, cls, "nativeViewCreate",
        "(Ljava/lang/String;Ljava/lang/String;)I");
    h->m_native_view_update = (*env)->GetMethodID(env, cls, "nativeViewUpdate",
        "(ILjava/lang/String;)V");
    h->m_native_view_destroy = (*env)->GetMethodID(env, cls, "nativeViewDestroy", "(I)V");
    h->m_storage_get = (*env)->GetMethodID(env, cls, "nativeStorageGet",
        "(Ljava/lang/String;)[B");
    h->m_storage_set = (*env)->GetMethodID(env, cls, "nativeStorageSet",
        "(Ljava/lang/String;Ljava/lang/String;)V");
    h->m_storage_remove = (*env)->GetMethodID(env, cls, "nativeStorageRemove",
        "(Ljava/lang/String;)V");
    h->m_storage_clear = (*env)->GetMethodID(env, cls, "nativeStorageClear", "()V");
    h->m_storage_keys = (*env)->GetMethodID(env, cls, "nativeStorageKeys",
        "()Ljava/lang/String;");
    h->m_ime_show = (*env)->GetMethodID(env, cls, "nativeImeShow",
        "(ILjava/lang/String;II)V");
    h->m_ime_hide = (*env)->GetMethodID(env, cls, "nativeImeHide", "()V");
    h->m_cache_get = (*env)->GetMethodID(env, cls, "nativeCacheGet",
        "(Ljava/lang/String;)[B");
    h->m_cache_put = (*env)->GetMethodID(env, cls, "nativeCachePut",
        "(Ljava/lang/String;[B)V");
    (*env)->DeleteLocalRef(env, cls);

    jfloatArray tmp = (*env)->NewFloatArray(env, 4);
    h->measure_out = (jfloatArray)(*env)->NewGlobalRef(env, tmp);
    (*env)->DeleteLocalRef(env, tmp);

    h->host.struct_size        = sizeof(jsrv_host);
    h->host.user               = h;
    h->host.log                = host_log;
    h->host.invalidate         = host_invalidate;
    h->host.http_request       = host_http_request;
    h->host.http_cancel        = host_http_cancel;
    h->host.resolve_font       = host_resolve_font;
    h->host.measure_text       = host_measure_text;
    h->host.break_text         = host_break_text;
    h->host.module_call        = host_module_call;
    h->host.image_request      = host_image_request;
    h->host.image_release      = host_image_release;
    h->host.native_view_create = host_native_view_create;
    h->host.native_view_update = host_native_view_update;
    h->host.native_view_destroy= host_native_view_destroy;
    h->host.storage_get        = host_storage_get;
    h->host.storage_set        = host_storage_set;
    h->host.storage_remove     = host_storage_remove;
    h->host.storage_clear      = host_storage_clear;
    h->host.storage_keys       = host_storage_keys;
    h->host.ime_show           = host_ime_show;
    h->host.ime_hide           = host_ime_hide;
    h->host.cache_get          = host_cache_get;
    h->host.cache_put          = host_cache_put;
    h->host.cache_free         = host_cache_free;
    return h;
}

void android_host_destroy(JNIEnv* env, android_host* h) {
    if (!h) return;
    if (h->measure_out) (*env)->DeleteGlobalRef(env, h->measure_out);
    if (h->peer) (*env)->DeleteGlobalRef(env, h->peer);
    free(h);
}
