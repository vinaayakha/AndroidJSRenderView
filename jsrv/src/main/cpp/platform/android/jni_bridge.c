/*
 * JNI surface for dev.jsrv.JsRenderView.
 *
 * Everything here runs on the thread that owns the runtime. The Kotlin side
 * guarantees that is a single thread for the life of the view.
 */
#include <jni.h>
#include <stdlib.h>
#include <string.h>

#include "core/internal.h"
#include "platform/android/android_host.h"

#define JNI_FN(name) Java_dev_jsrv_JsRenderView_##name

typedef struct jsrv_peer {
    android_host* host;
    jsrv_runtime* runtime;
    jsrv_view*    view;
} jsrv_peer;

static jsrv_peer* peer_of(jlong handle) { return (jsrv_peer*)(intptr_t)handle; }

/* Borrowed UTF-8 view of a jstring, freed by release_str. */
typedef struct jstr {
    JNIEnv*     env;
    jstring     obj;
    const char* ptr;
    size_t      len;
} jstr;

static jstr take_str(JNIEnv* env, jstring s) {
    jstr out = {env, s, NULL, 0};
    if (!s) return out;
    out.ptr = (*env)->GetStringUTFChars(env, s, NULL);
    out.len = out.ptr ? strlen(out.ptr) : 0;
    return out;
}

static void release_str(jstr* s) {
    if (s->ptr) (*s->env)->ReleaseStringUTFChars(s->env, s->obj, s->ptr);
    s->ptr = NULL;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

JNIEXPORT jlong JNICALL JNI_FN(nCreate)(JNIEnv* env, jobject thiz,
                                        jfloat density, jfloat font_scale,
                                        jboolean dark, jboolean rtl,
                                        jstring route) {
    jsrv_peer* p = (jsrv_peer*)calloc(1, sizeof(jsrv_peer));
    if (!p) return 0;

    p->host = android_host_create(env, thiz);
    if (!p->host) { free(p); return 0; }

    jsrv_runtime_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size        = sizeof(cfg);
    cfg.abi_version        = JSRV_ABI_VERSION;
    cfg.engine             = NULL;              /* built-in QuickJS */
    cfg.device_pixel_ratio = density;

    p->runtime = jsrv_runtime_create(&cfg, &p->host->host);
    if (!p->runtime) {
        android_host_destroy(env, p->host);
        free(p);
        return 0;
    }

    jstr r = take_str(env, route);
    jsrv_view_config vcfg;
    memset(&vcfg, 0, sizeof(vcfg));
    vcfg.struct_size  = sizeof(vcfg);
    vcfg.density      = density;
    vcfg.font_scale   = font_scale;
    vcfg.dark_mode    = (uint8_t)(dark != 0);
    vcfg.rtl          = (uint8_t)(rtl != 0);
    vcfg.initial_route.ptr = r.ptr;
    vcfg.initial_route.len = r.len;

    p->view = jsrv_view_create(p->runtime, &vcfg);
    release_str(&r);

    if (!p->view) {
        jsrv_runtime_destroy(p->runtime);
        android_host_destroy(env, p->host);
        free(p);
        return 0;
    }
    return (jlong)(intptr_t)p;
}

JNIEXPORT void JNICALL JNI_FN(nDestroy)(JNIEnv* env, jobject thiz, jlong handle) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return;
    /* The runtime owns the views; destroying it tears them down in order. */
    jsrv_runtime_destroy(p->runtime);
    android_host_destroy(env, p->host);
    free(p);
}

JNIEXPORT jstring JNICALL JNI_FN(nVersion)(JNIEnv* env, jclass cls) {
    return (*env)->NewStringUTF(env, jsrv_version_string());
}

/* ------------------------------------------------------------------ */
/* Loading and routing                                                 */
/* ------------------------------------------------------------------ */

JNIEXPORT jint JNICALL JNI_FN(nLoadUrl)(JNIEnv* env, jobject thiz, jlong handle,
                                        jstring url) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return JSRV_ERR_BAD_STATE;
    jstr u = take_str(env, url);
    jsrv_str s = {u.ptr, u.len};
    jsrv_status st = jsrv_view_load_url(p->view, s);
    release_str(&u);
    return (jint)st;
}

JNIEXPORT jint JNICALL JNI_FN(nLoadHtml)(JNIEnv* env, jobject thiz, jlong handle,
                                         jstring html, jstring base) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return JSRV_ERR_BAD_STATE;
    jstr h = take_str(env, html);
    jstr b = take_str(env, base);
    jsrv_str hs = {h.ptr, h.len};
    jsrv_str bs = {b.ptr, b.len};
    jsrv_status st = jsrv_view_load_html(p->view, hs, bs);
    release_str(&h);
    release_str(&b);
    return (jint)st;
}

JNIEXPORT jint JNICALL JNI_FN(nOpen)(JNIEnv* env, jobject thiz, jlong handle,
                                     jstring route) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return JSRV_ERR_BAD_STATE;
    jstr r = take_str(env, route);
    jsrv_str s = {r.ptr, r.len};
    jsrv_status st = jsrv_view_open(p->view, s);
    release_str(&r);
    return (jint)st;
}

/* ------------------------------------------------------------------ */
/* Document history                                                    */
/* ------------------------------------------------------------------ */

JNIEXPORT jboolean JNICALL JNI_FN(nCanGoBack)(JNIEnv* env, jobject thiz, jlong h) {
    jsrv_peer* p = peer_of(h);
    return p && jsrv_view_can_go_back(p->view) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL JNI_FN(nCanGoForward)(JNIEnv* env, jobject thiz, jlong h) {
    jsrv_peer* p = peer_of(h);
    return p && jsrv_view_can_go_forward(p->view) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL JNI_FN(nHistoryLength)(JNIEnv* env, jobject thiz, jlong h) {
    jsrv_peer* p = peer_of(h);
    return p ? (jint)jsrv_view_history_length(p->view) : 0;
}

JNIEXPORT jstring JNICALL JNI_FN(nCurrentUrl)(JNIEnv* env, jobject thiz, jlong h) {
    jsrv_peer* p = peer_of(h);
    if (!p) return NULL;
    const char* url = jsrv_view_current_url(p->view);
    return url ? (*env)->NewStringUTF(env, url) : NULL;
}

JNIEXPORT jboolean JNICALL JNI_FN(nGoBack)(JNIEnv* env, jobject thiz, jlong h) {
    jsrv_peer* p = peer_of(h);
    return p && jsrv_view_go_back(p->view) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL JNI_FN(nGoForward)(JNIEnv* env, jobject thiz, jlong h) {
    jsrv_peer* p = peer_of(h);
    return p && jsrv_view_go_forward(p->view) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL JNI_FN(nReload)(JNIEnv* env, jobject thiz, jlong h) {
    jsrv_peer* p = peer_of(h);
    return p && jsrv_view_reload(p->view) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL JNI_FN(nGoBackOrRoute)(JNIEnv* env, jobject thiz, jlong h) {
    jsrv_peer* p = peer_of(h);
    return p && jsrv_view_go_back_or_route(p->view) ? JNI_TRUE : JNI_FALSE;
}

/* ------------------------------------------------------------------ */
/* Geometry and frames                                                 */
/* ------------------------------------------------------------------ */

JNIEXPORT void JNICALL JNI_FN(nResize)(JNIEnv* env, jobject thiz, jlong handle,
                                       jfloat w, jfloat h) {
    jsrv_peer* p = peer_of(handle);
    if (p) jsrv_view_resize(p->view, w, h);
}

JNIEXPORT void JNICALL JNI_FN(nSetDarkMode)(JNIEnv* env, jobject thiz,
                                            jlong handle, jboolean dark) {
    jsrv_peer* p = peer_of(handle);
    if (p) jsrv_view_set_dark_mode(p->view, dark != 0);
}

JNIEXPORT void JNICALL JNI_FN(nSetActive)(JNIEnv* env, jobject thiz,
                                          jlong handle, jboolean active) {
    jsrv_peer* p = peer_of(handle);
    if (p) jsrv_view_set_active(p->view, active != 0);
}

/** Writes {width, height} into out[0..1]. */
JNIEXPORT void JNICALL JNI_FN(nMeasure)(JNIEnv* env, jobject thiz, jlong handle,
                                        jfloat max_w, jfloat max_h,
                                        jfloatArray out) {
    jsrv_peer* p = peer_of(handle);
    jfloat vals[2] = {0.f, 0.f};
    if (p) {
        jsrv_size s = jsrv_view_measure(p->view, max_w, max_h);
        vals[0] = s.width;
        vals[1] = s.height;
    }
    (*env)->SetFloatArrayRegion(env, out, 0, 2, vals);
}

/**
 * Produce a frame and hand back its two buffers as direct ByteBuffers.
 * Nothing is copied: the buffers alias native memory that stays valid until
 * the next call for this view.
 *
 * out_meta receives {cmdWords, dataLen, frameNumber}.
 */
JNIEXPORT jobjectArray JNICALL JNI_FN(nProduceFrame)(JNIEnv* env, jobject thiz,
                                                     jlong handle,
                                                     jlongArray out_meta) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return NULL;

    jsrv_frame frame;
    if (jsrv_view_produce_frame(p->view, &frame) != JSRV_OK) return NULL;

    jlong meta[3] = {(jlong)frame.cmd_words, (jlong)frame.data_len,
                     (jlong)frame.frame_number};
    (*env)->SetLongArrayRegion(env, out_meta, 0, 3, meta);

    jobject cmds = frame.cmd_words
        ? (*env)->NewDirectByteBuffer(env, (void*)frame.cmds,
                                      (jlong)(frame.cmd_words * sizeof(uint32_t)))
        : NULL;
    jobject data = frame.data_len
        ? (*env)->NewDirectByteBuffer(env, (void*)frame.data, (jlong)frame.data_len)
        : NULL;

    jclass bb = (*env)->FindClass(env, "java/nio/ByteBuffer");
    jobjectArray arr = (*env)->NewObjectArray(env, 2, bb, NULL);
    (*env)->SetObjectArrayElement(env, arr, 0, cmds);
    (*env)->SetObjectArrayElement(env, arr, 1, data);
    (*env)->DeleteLocalRef(env, bb);
    return arr;
}

JNIEXPORT jboolean JNICALL JNI_FN(nNeedsFrame)(JNIEnv* env, jobject thiz,
                                               jlong handle) {
    jsrv_peer* p = peer_of(handle);
    return p && jsrv_view_needs_frame(p->view) ? JNI_TRUE : JNI_FALSE;
}

/** Runs timers/microtasks. Returns ms until the next timer, or -1. */
JNIEXPORT jlong JNICALL JNI_FN(nPump)(JNIEnv* env, jobject thiz, jlong handle) {
    jsrv_peer* p = peer_of(handle);
    return p ? (jlong)jsrv_runtime_pump(p->runtime) : -1;
}

/* ------------------------------------------------------------------ */
/* Input                                                               */
/* ------------------------------------------------------------------ */

JNIEXPORT jboolean JNICALL JNI_FN(nPointer)(JNIEnv* env, jobject thiz, jlong handle,
                                            jint pointer_id, jint action,
                                            jfloat x, jfloat y, jlong time_ms) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return JNI_FALSE;
    jsrv_pointer_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.struct_size = sizeof(ev);
    ev.pointer_id  = pointer_id;
    ev.action      = (jsrv_pointer_action)action;
    ev.x = x;
    ev.y = y;
    ev.time_ms = time_ms;
    return jsrv_view_dispatch_pointer(p->view, &ev) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL JNI_FN(nKey)(JNIEnv* env, jobject thiz, jlong handle,
                                        jint key_code, jint meta, jboolean down,
                                        jstring chars) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return JNI_FALSE;
    jstr c = take_str(env, chars);
    jsrv_str s = {c.ptr, c.len};
    int r = jsrv_view_dispatch_key(p->view, key_code, meta, down != 0, s);
    release_str(&c);
    return r ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL JNI_FN(nBack)(JNIEnv* env, jobject thiz, jlong handle) {
    jsrv_peer* p = peer_of(handle);
    return p && jsrv_view_dispatch_back(p->view) ? JNI_TRUE : JNI_FALSE;
}

/* ------------------------------------------------------------------ */
/* Text editing                                                        */
/* ------------------------------------------------------------------ */

JNIEXPORT void JNICALL JNI_FN(nImeCommit)(JNIEnv* env, jobject thiz, jlong handle,
                                          jstring text) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return;
    jstr t = take_str(env, text);
    jsrv_str s = {t.ptr, t.len};
    jsrv_view_ime_commit(p->view, s);
    release_str(&t);
}

JNIEXPORT void JNICALL JNI_FN(nImeCompose)(JNIEnv* env, jobject thiz, jlong handle,
                                           jstring text) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return;
    jstr t = take_str(env, text);
    jsrv_str s = {t.ptr, t.len};
    jsrv_view_ime_set_composing(p->view, s);
    release_str(&t);
}

JNIEXPORT void JNICALL JNI_FN(nImeDelete)(JNIEnv* env, jobject thiz, jlong handle,
                                          jint before, jint after) {
    jsrv_peer* p = peer_of(handle);
    if (p) jsrv_view_ime_delete(p->view, before, after);
}

JNIEXPORT jstring JNICALL JNI_FN(nFocusedText)(JNIEnv* env, jobject thiz,
                                               jlong handle) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return NULL;
    char* text = NULL;
    size_t len = 0;
    if (jsrv_view_focused_text(p->view, &text, &len) != JSRV_OK || !text) return NULL;
    jstring out = (*env)->NewStringUTF(env, text);
    jsrv_free(text);
    return out;
}

JNIEXPORT jboolean JNICALL JNI_FN(nClearFocus)(JNIEnv* env, jobject thiz,
                                               jlong handle) {
    jsrv_peer* p = peer_of(handle);
    return p && jsrv_view_clear_focus(p->view) ? JNI_TRUE : JNI_FALSE;
}

/* ------------------------------------------------------------------ */
/* Async delivery                                                      */
/* ------------------------------------------------------------------ */

JNIEXPORT void JNICALL JNI_FN(nDeliverHttp)(JNIEnv* env, jobject thiz, jlong handle,
                                            jlong req_id, jint status,
                                            jbyteArray body, jstring error) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return;

    jbyte* bytes = NULL;
    jsize len = 0;
    if (body) {
        len = (*env)->GetArrayLength(env, body);
        bytes = (*env)->GetByteArrayElements(env, body, NULL);
    }
    jstr err = take_str(env, error);

    jsrv_runtime_deliver_http(p->runtime, (uint64_t)req_id, status, NULL,
                              (const uint8_t*)bytes, (size_t)len,
                              err.ptr && err.len ? err.ptr : NULL);

    release_str(&err);
    if (bytes) (*env)->ReleaseByteArrayElements(env, body, bytes, JNI_ABORT);
}

JNIEXPORT void JNICALL JNI_FN(nSettleCall)(JNIEnv* env, jobject thiz, jlong handle,
                                           jlong call_id, jstring result,
                                           jstring error) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return;
    jstr r = take_str(env, result);
    jstr e = take_str(env, error);
    jsrv_str rs = {r.ptr, r.len};
    jsrv_runtime_settle_call(p->runtime, (uint64_t)call_id, rs,
                             e.ptr && e.len ? e.ptr : NULL);
    release_str(&r);
    release_str(&e);
}

JNIEXPORT void JNICALL JNI_FN(nDeliverImage)(JNIEnv* env, jobject thiz,
                                             jlong handle, jint image_id,
                                             jfloat width, jfloat height,
                                             jboolean ok) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return;
    jsrv_runtime_deliver_image(p->runtime, (uint32_t)image_id, width, height, ok != 0);
}

JNIEXPORT void JNICALL JNI_FN(nEmit)(JNIEnv* env, jobject thiz, jlong handle,
                                     jstring name, jstring payload) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return;
    jstr n = take_str(env, name);
    jstr pl = take_str(env, payload);
    jsrv_str ns = {n.ptr, n.len};
    jsrv_str ps = {pl.ptr, pl.len};
    jsrv_runtime_emit(p->runtime, ns, ps);
    release_str(&n);
    release_str(&pl);
}

/* ------------------------------------------------------------------ */
/* Runtime layer bootstrap and state                                   */
/* ------------------------------------------------------------------ */

JNIEXPORT void JNICALL JNI_FN(nSetUserAgent)(JNIEnv* env, jobject thiz,
                                             jlong handle, jstring ua) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return;
    jstr u = take_str(env, ua);
    jsrv_str s = {u.ptr, u.len};
    jsrv_runtime_set_user_agent(p->runtime, s);
    release_str(&u);
}

/**
 * Hand the JS runtime layer to the runtime, which keeps a copy and
 * re-evaluates it after every navigation. Called once at construction.
 */
JNIEXPORT jstring JNICALL JNI_FN(nSetRuntimeLayer)(JNIEnv* env, jobject thiz,
                                                   jlong handle, jstring source,
                                                   jstring name) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return (*env)->NewStringUTF(env, "no runtime");

    jstr s = take_str(env, source);
    jstr n = take_str(env, name);
    jsrv_str ss = {s.ptr, s.len};
    jsrv_str ns = {n.ptr, n.len};

    jsrv_status st = jsrv_runtime_set_runtime_layer(p->runtime, ss, ns);
    release_str(&s);
    release_str(&n);

    return st == JSRV_OK ? NULL
                         : (*env)->NewStringUTF(env, "runtime layer failed; see logcat");
}

JNIEXPORT jbyteArray JNICALL JNI_FN(nSaveState)(JNIEnv* env, jobject thiz,
                                                jlong handle) {
    jsrv_peer* p = peer_of(handle);
    if (!p) return NULL;
    uint8_t* data = NULL;
    size_t len = 0;
    if (jsrv_view_save_state(p->view, &data, &len) != JSRV_OK || !data) return NULL;

    jbyteArray arr = (*env)->NewByteArray(env, (jsize)len);
    if (arr) (*env)->SetByteArrayRegion(env, arr, 0, (jsize)len, (const jbyte*)data);
    jsrv_free(data);
    return arr;
}

JNIEXPORT void JNICALL JNI_FN(nRestoreState)(JNIEnv* env, jobject thiz,
                                             jlong handle, jbyteArray data) {
    jsrv_peer* p = peer_of(handle);
    if (!p || !data) return;
    jsize len = (*env)->GetArrayLength(env, data);
    jbyte* bytes = (*env)->GetByteArrayElements(env, data, NULL);
    if (bytes) {
        jsrv_view_restore_state(p->view, (const uint8_t*)bytes, (size_t)len);
        (*env)->ReleaseByteArrayElements(env, data, bytes, JNI_ABORT);
    }
}
