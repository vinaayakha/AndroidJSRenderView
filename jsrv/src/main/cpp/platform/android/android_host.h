#ifndef JSRV_ANDROID_HOST_H_
#define JSRV_ANDROID_HOST_H_

#include <jni.h>

#include "jsrv/jsrv.h"

/*
 * One of these per JsRenderView. It owns the JNI plumbing back into Kotlin
 * and is what `jsrv_host.user` points at.
 */
typedef struct android_host {
    JavaVM*   vm;
    jobject   peer;          /* global ref to the Kotlin JsRenderView       */
    jsrv_host host;

    /* Cached method ids: resolved once, called on every frame. */
    jmethodID m_invalidate;
    jmethodID m_http_request;
    jmethodID m_http_cancel;
    jmethodID m_resolve_font;
    jmethodID m_measure_text;
    jmethodID m_break_text;
    jmethodID m_module_call;
    jmethodID m_image_request;
    jmethodID m_image_release;
    jmethodID m_native_view_create;
    jmethodID m_native_view_update;
    jmethodID m_native_view_destroy;
    jmethodID m_storage_get;
    jmethodID m_storage_set;
    jmethodID m_storage_remove;
    jmethodID m_storage_clear;
    jmethodID m_storage_keys;
    jmethodID m_ime_show;
    jmethodID m_ime_hide;
    jmethodID m_cache_get;
    jmethodID m_cache_put;

    /* Scratch buffer the text callbacks reuse so measuring a run does not
     * allocate a Java array per call. */
    jfloatArray measure_out;
} android_host;

android_host* android_host_create(JNIEnv*, jobject peer);
void          android_host_destroy(JNIEnv*, android_host*);

/** Attach the calling thread if needed; returns NULL on failure. */
JNIEnv* android_host_env(android_host*, int* out_needs_detach);

#endif
