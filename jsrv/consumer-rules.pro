# Native callbacks are resolved by name from C; obfuscating them breaks the
# bridge at runtime with no compile-time warning.
-keepclassmembers class dev.jsrv.JsRenderView {
    private void nativeInvalidate();
    private void nativeHttpRequest(long, java.lang.String, java.lang.String, byte[]);
    private void nativeHttpCancel(long);
    private int  nativeResolveFont(java.lang.String, float, int, boolean);
    private void nativeMeasureText(int, java.lang.String, float[]);
    private int  nativeBreakText(int, java.lang.String, float, float[]);
    private void nativeModuleCall(long, java.lang.String, java.lang.String, java.lang.String);
    private int  nativeViewCreate(java.lang.String, java.lang.String);
    private void nativeViewUpdate(int, java.lang.String);
    private void nativeViewDestroy(int);
    private void nativeImageRequest(int, java.lang.String);
    private void nativeImageRelease(int);
    private void nativeImeShow(int, java.lang.String, int, int);
    private void nativeImeHide();
    private byte[] nativeStorageGet(java.lang.String);
    private void nativeStorageSet(java.lang.String, java.lang.String);
    private void nativeStorageRemove(java.lang.String);
    private void nativeStorageClear();
    private java.lang.String nativeStorageKeys();
    private byte[] nativeCacheGet(java.lang.String);
    private void nativeCachePut(java.lang.String, byte[]);
    native <methods>;
}
-keep class dev.jsrv.NativeModule { *; }
-keep class dev.jsrv.Responder { *; }
