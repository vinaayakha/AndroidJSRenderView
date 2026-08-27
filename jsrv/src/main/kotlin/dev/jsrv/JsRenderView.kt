package dev.jsrv

import android.content.Context
import android.content.pm.PackageManager
import android.content.res.Configuration
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.Parcelable
import android.util.AttributeSet
import android.util.Log
import android.text.InputType
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputMethodManager
import androidx.core.content.ContextCompat
import androidx.lifecycle.DefaultLifecycleObserver
import androidx.lifecycle.LifecycleOwner
import okhttp3.Call
import okhttp3.Callback
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors

/**
 * A View that runs a JavaScript single-page app and paints it natively.
 *
 * ```
 * <dev.jsrv.JsRenderView
 *     android:layout_width="match_parent"
 *     android:layout_height="match_parent"
 *     app:src="https://myDomain.tld/index.html"
 *     app:open="/settings" />
 * ```
 *
 * Threading: the JS runtime, layout and paint all run on the UI thread.
 * That is deliberate for v1 — it makes `onMeasure` honest (it can ask the
 * real layout engine for a size) and removes a whole class of commit-race
 * bugs. Frame production is a single call, so moving it to its own thread
 * later is a change to this class and nothing below it.
 *
 * Subclass hooks: [onScriptError], [onPageLoaded], [registerNativeView].
 */
open class JsRenderView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
    defStyleAttr: Int = 0,
) : ViewGroup(context, attrs, defStyleAttr), DefaultLifecycleObserver {

    private var handle: Long = 0L
    private val renderer = DisplayListRenderer()
    private val fonts: FontRegistry
    private val mainHandler = Handler(Looper.getMainLooper())

    private val frameMeta = LongArray(3)
    private val measureOut = FloatArray(2)

    private val modules = HashMap<String, NativeModule>()
    private val modulePolicies = HashMap<String, ModulePolicy>()
    private val images = HashMap<Int, Bitmap>()
    private var loadedOrigin: String? = null
    private val nativeViewFactories = HashMap<String, (Context) -> View>()
    private val nativeViews = HashMap<Int, View>()
    private var nextNativeViewId = 1

    private val inFlight = ConcurrentHashMap<Long, Call>()
    private val ioExecutor = Executors.newCachedThreadPool()

    private var pendingSrc: String? = null
    private var pumpScheduled = false

    /** Non-null while a JS text field holds focus and the IME is up. */
    private var imeInputType: Int? = null
    private var storagePrefs: android.content.SharedPreferences? = null


    /**
     * Sent with every request and reported as `navigator.userAgent`.
     *
     * Claims to be Chrome on Android because that is what content
     * negotiation is keyed on; the jsrv token is appended so servers that
     * care can still tell.
     */
    var userAgent: String = defaultUserAgent()
        set(value) {
            field = value
            if (handle != 0L) nSetUserAgent(handle, value)
        }

    private fun defaultUserAgent(): String {
        val release = Build.VERSION.RELEASE ?: "13"
        val model = Build.MODEL ?: "Android"
        return "Mozilla/5.0 (Linux; Android $release; $model) AppleWebKit/537.36 " +
            "(KHTML, like Gecko) Chrome/128.0.0.0 Mobile Safari/537.36 jsrv/$VERSION"
    }

    /** Route handed to the SPA on load, and settable at any time. */
    var open: String = "/"
        set(value) {
            field = value
            if (handle != 0L) nOpen(handle, value)
        }

    private val http: OkHttpClient by lazy { createHttpClient() }

    init {
        // ViewGroup skips onDraw unless it believes it has something to paint.
        setWillNotDraw(false)
        val density = resources.displayMetrics.density
        fonts = FontRegistry(density)

        var srcAttr: String? = null
        var openAttr = "/"
        if (attrs != null) {
            val ta = context.obtainStyledAttributes(attrs, R.styleable.JsRenderView)
            try {
                srcAttr = ta.getString(R.styleable.JsRenderView_src)
                openAttr = ta.getString(R.styleable.JsRenderView_open) ?: "/"
            } finally {
                ta.recycle()
            }
        }
        open = openAttr

        val dark = (resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
            Configuration.UI_MODE_NIGHT_YES
        val rtl = resources.configuration.layoutDirection == LAYOUT_DIRECTION_RTL

        handle = nCreate(density, resources.configuration.fontScale, dark, rtl, openAttr)
        if (handle == 0L) {
            Log.e(TAG, "failed to create native runtime")
        } else {
            installRuntimeLayer()
            nSetUserAgent(handle, userAgent)
            // Device info, toasts, clipboard and share are not app-specific;
            // making every host re-author them is boilerplate that also
            // multiplies the chances of a threading or permission mistake.
            registerStandardModules()
            pendingSrc = srcAttr
        }
    }

    // ---------------------------------------------------------------- API

    /**
     * Load an SPA entry point. Fetch, parse and evaluation are asynchronous.
     *
     * Replaces the current document rather than merging into it, and pushes
     * a history entry. Both happen natively: history is SDK behaviour, and
     * leaving it up here would mean every embedder reimplementing it against
     * a load_url that records nothing.
     */
    fun load(url: String) {
        if (handle == 0L) return
        beginNavigation(originOf(url))
        val status = nLoadUrl(handle, url)
        if (status != 0) onScriptError("load failed with status $status", null)
    }

    /** Load from an in-memory document; `baseUrl` resolves relative references. */
    @JvmOverloads
    fun loadHtml(html: String, baseUrl: String = "about:blank") {
        if (handle == 0L) return
        beginNavigation(originOf(baseUrl))
        nLoadHtml(handle, html, baseUrl)
    }

    /** Host-side bookkeeping that the native teardown cannot do for us. */
    private fun beginNavigation(origin: String?) {
        pendingSrc = null
        inFlight.values.forEach { it.cancel() }
        inFlight.clear()
        images.clear()
        imeInputType = null
        loadedOrigin = origin
        storagePrefs = null
    }

    /** scheme://host[:port] of the document currently loaded, if any. */
    val documentOrigin: String? get() = loadedOrigin

    private fun originOf(url: String): String? {
        val schemeEnd = url.indexOf("://")
        if (schemeEnd < 0) return null
        val rest = url.substring(schemeEnd + 3)
        val slash = rest.indexOf('/')
        val authority = if (slash < 0) rest else rest.substring(0, slash)
        return url.substring(0, schemeEnd) + "://" + authority
    }

    // --------------------------------------------------- Document history

    val canGoBack: Boolean get() = handle != 0L && nCanGoBack(handle)
    val canGoForward: Boolean get() = handle != 0L && nCanGoForward(handle)
    val historyLength: Int get() = if (handle == 0L) 0 else nHistoryLength(handle)

    /** Current document URL, or null before the first load. */
    val currentUrl: String? get() = if (handle == 0L) null else nCurrentUrl(handle)

    /** Each returns false if there was nowhere to go. */
    fun goBack(): Boolean = navigateVia { nGoBack(it) }
    fun goForward(): Boolean = navigateVia { nGoForward(it) }
    fun reload(): Boolean = navigateVia { nReload(it) }

    /**
     * Back-press handling in the order a browser uses: the page's own router
     * first, then document history. False means the host should handle it.
     */
    fun goBackOrRoute(): Boolean = navigateVia { nGoBackOrRoute(it) }

    private inline fun navigateVia(action: (Long) -> Boolean): Boolean {
        if (handle == 0L) return false
        beginNavigation(loadedOrigin)
        val moved = action(handle)
        if (moved) loadedOrigin = currentUrl?.let { originOf(it) }
        return moved
    }

    // ---------------------------------------------------- Native modules

    /**
     * Register the SDK's standard modules (device, toast, clipboard, share).
     *
     * Called automatically at construction. Pass a [ModulePolicy] to scope
     * them, or call [unregisterModule] to drop any you do not want exposed
     * to the document you are about to load.
     */
    @JvmOverloads
    fun registerStandardModules(policy: ModulePolicy = ModulePolicy()) {
        StandardModules.defaults(context).forEach { registerModule(it, policy) }
    }

    /**
     * How the SDK asks for a runtime permission a module needs but does not
     * have. Without one, calls into such a module are rejected rather than
     * failing somewhere deeper and less legible.
     */
    var permissionRequester: PermissionRequester? = null

    /**
     * Expose a host capability to JS as `Native.<module.name>`.
     *
     * [policy] scopes it to specific document origins, which matters because
     * the JS came off a server: registering a camera module unconditionally
     * hands it to whatever that server serves next.
     */
    @JvmOverloads
    fun registerModule(module: NativeModule, policy: ModulePolicy = ModulePolicy()) {
        modules[module.name] = module
        modulePolicies[module.name] = policy
    }

    fun unregisterModule(name: String) {
        modules.remove(name)
        modulePolicies.remove(name)
    }

    /** Let JS place a real Android View with `<native-view type="...">`. */
    fun registerNativeView(type: String, factory: (Context) -> View) {
        nativeViewFactories[type] = factory
    }

    /** Push an event into JS; the app receives it via its own event API. */
    fun emit(name: String, payload: JSONObject = JSONObject()) {
        if (handle != 0L) nEmit(handle, name, payload.toString())
    }

    /** Override to surface script failures; the default logs them. */
    protected open fun onScriptError(message: String, stack: String?) {
        Log.e(TAG, message + (stack?.let { "\n$it" } ?: ""))
    }

    protected open fun onPageLoaded() {}

    /** Returns true if the SPA's own router consumed the back press. */
    fun dispatchBackPressed(): Boolean = handle != 0L && nBack(handle)

    // ------------------------------------------------------- View lifecycle

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        if (handle == 0L) return
        nSetActive(handle, true)
        pendingSrc?.let { pendingSrc = null; load(it) }
        scheduleFrame()
    }

    override fun onDetachedFromWindow() {
        // Stop burning frames for a view nobody can see. State is kept so a
        // RecyclerView rebind resumes instead of reloading.
        if (handle != 0L) nSetActive(handle, false)
        mainHandler.removeCallbacksAndMessages(null)
        super.onDetachedFromWindow()
    }

    override fun onWindowVisibilityChanged(visibility: Int) {
        super.onWindowVisibilityChanged(visibility)
        if (handle == 0L) return
        val visible = visibility == VISIBLE
        nSetActive(handle, visible)
        if (visible) scheduleFrame()
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        if (handle == 0L) {
            super.onMeasure(widthMeasureSpec, heightMeasureSpec)
            return
        }

        val wMode = MeasureSpec.getMode(widthMeasureSpec)
        val hMode = MeasureSpec.getMode(heightMeasureSpec)
        val wSize = MeasureSpec.getSize(widthMeasureSpec)
        val hSize = MeasureSpec.getSize(heightMeasureSpec)

        val density = resources.displayMetrics.density
        val exactW = wMode == MeasureSpec.EXACTLY
        val exactH = hMode == MeasureSpec.EXACTLY

        if (exactW && exactH) {
            nResize(handle, wSize / density, hSize / density)
            setMeasuredDimension(wSize, hSize)
            return
        }

        // wrap_content: ask the real layout engine what the content wants.
        val maxW = if (wMode == MeasureSpec.UNSPECIFIED) 0f else wSize / density
        val maxH = if (hMode == MeasureSpec.UNSPECIFIED) 0f else hSize / density
        nMeasure(handle, maxW, maxH, measureOut)

        val w = if (exactW) wSize else
            resolveSize((measureOut[0] * density).toInt(), widthMeasureSpec)
        val h = if (exactH) hSize else
            resolveSize((measureOut[1] * density).toInt(), heightMeasureSpec)

        nResize(handle, w / density, h / density)
        setMeasuredDimension(w, h)
    }

    override fun onLayout(changed: Boolean, l: Int, t: Int, r: Int, b: Int) {
        // Children here are only host views the JS tree asked for; their
        // frames come from the display list, not from this pass.
        for (i in 0 until childCount) {
            val child = getChildAt(i)
            val lp = child.layoutParams as? NativeViewLayoutParams ?: continue
            child.layout(lp.frameLeft, lp.frameTop, lp.frameRight, lp.frameBottom)
        }
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (handle == 0L) return
        val dark = (newConfig.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
            Configuration.UI_MODE_NIGHT_YES
        nSetDarkMode(handle, dark)
        fonts.setDensity(resources.displayMetrics.density)
        scheduleFrame()
    }

    override fun onDraw(canvas: Canvas) {
        if (handle == 0L) return

        val density = resources.displayMetrics.density
        val buffers = nProduceFrame(handle, frameMeta) ?: return
        val cmdWords = frameMeta[0].toInt()

        val save = canvas.save()
        // Native works in CSS pixels; one scale here keeps every coordinate
        // in the display list density-independent.
        canvas.scale(density, density)
        renderer.replay(
            canvas,
            buffers.getOrNull(0) as? ByteBuffer,
            cmdWords,
            buffers.getOrNull(1) as? ByteBuffer,
            fonts,
            images,
        )
        canvas.restoreToCount(save)

        applyPlacedViews(density)

        if (nNeedsFrame(handle)) postInvalidateOnAnimation()
    }

    // --------------------------------------------------------------- IME

    override fun onCheckIsTextEditor(): Boolean = imeInputType != null

    override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection? {
        val type = imeInputType ?: return null
        outAttrs.inputType = type
        outAttrs.imeOptions = EditorInfo.IME_ACTION_DONE or
            EditorInfo.IME_FLAG_NO_FULLSCREEN or
            EditorInfo.IME_FLAG_NO_EXTRACT_UI
        outAttrs.initialSelStart = -1
        outAttrs.initialSelEnd = -1
        return JsInputConnection()
    }

    /**
     * Bridges the IME to the focused JS field.
     *
     * `fullEditor = false` keeps this connection from pretending to own an
     * Editable: the text of record lives in the DOM, and mirroring it here
     * would give two sources of truth that drift the moment JS writes to
     * `input.value`.
     */
    private inner class JsInputConnection : BaseInputConnection(this@JsRenderView, false) {

        override fun commitText(text: CharSequence?, newCursorPosition: Int): Boolean {
            if (handle == 0L) return false
            nImeCommit(handle, text?.toString() ?: "")
            invalidate()
            scheduleFrame()
            return true
        }

        override fun setComposingText(text: CharSequence?, newCursorPosition: Int): Boolean {
            if (handle == 0L) return false
            nImeCompose(handle, text?.toString() ?: "")
            invalidate()
            scheduleFrame()
            return true
        }

        override fun finishComposingText(): Boolean {
            if (handle == 0L) return false
            // Freeze whatever is composing into committed text.
            nImeCommit(handle, "")
            return true
        }

        override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
            if (handle == 0L) return false
            nImeDelete(handle, beforeLength, afterLength)
            invalidate()
            scheduleFrame()
            return true
        }

        override fun getTextBeforeCursor(n: Int, flags: Int): CharSequence {
            val text = if (handle == 0L) null else nFocusedText(handle)
            return text?.takeLast(n) ?: ""
        }

        override fun getTextAfterCursor(n: Int, flags: Int): CharSequence = ""

        override fun sendKeyEvent(event: KeyEvent?): Boolean {
            if (event == null || handle == 0L) return false
            if (event.action != KeyEvent.ACTION_DOWN) return true
            return when (event.keyCode) {
                KeyEvent.KEYCODE_DEL -> { nImeDelete(handle, 1, 0); invalidate(); true }
                KeyEvent.KEYCODE_ENTER -> { hideIme(); true }
                else -> {
                    val ch = event.unicodeChar
                    if (ch != 0) { nImeCommit(handle, ch.toChar().toString()); invalidate(); true }
                    else false
                }
            }
        }

        override fun performEditorAction(actionCode: Int): Boolean {
            hideIme()
            return true
        }
    }

    @Suppress("unused")
    private fun nativeImeShow(kind: Int, current: String, selStart: Int, selEnd: Int) {
        imeInputType = when (kind) {
            1 -> InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS
            2 -> InputType.TYPE_CLASS_NUMBER
            3 -> InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
            4 -> InputType.TYPE_CLASS_PHONE
            5 -> InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            else -> InputType.TYPE_CLASS_TEXT
        }
        isFocusable = true
        isFocusableInTouchMode = true
        requestFocus()
        // The IME caches the editor's attributes, so it has to be told they
        // changed before show() will pick up a different input type.
        val imm = context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
        imm?.restartInput(this)
        imm?.showSoftInput(this, InputMethodManager.SHOW_IMPLICIT)
    }

    @Suppress("unused")
    private fun nativeImeHide() {
        imeInputType = null
        val imm = context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
        imm?.hideSoftInputFromWindow(windowToken, 0)
    }

    private fun hideIme() {
        if (handle != 0L) nClearFocus(handle)
        nativeImeHide()
        invalidate()
        scheduleFrame()
    }

    // ------------------------------------------------------- Storage

    private fun prefs(): android.content.SharedPreferences {
        storagePrefs?.let { return it }
        // Scoped per origin, the way a browser scopes localStorage: one
        // page's data must not be readable by the next page the server
        // decides to serve.
        val scope = loadedOrigin?.let { "jsrv_ls_" + it.hashCode().toUInt().toString(16) }
            ?: "jsrv_ls_default"
        return context.getSharedPreferences(scope, Context.MODE_PRIVATE)
            .also { storagePrefs = it }
    }

    @Suppress("unused")
    private fun nativeStorageGet(key: String): ByteArray? =
        prefs().getString(key, null)?.toByteArray(Charsets.UTF_8)

    @Suppress("unused")
    private fun nativeStorageSet(key: String, value: String) {
        prefs().edit().putString(key, value).apply()
    }

    @Suppress("unused")
    private fun nativeStorageRemove(key: String) {
        prefs().edit().remove(key).apply()
    }

    @Suppress("unused")
    private fun nativeStorageClear() {
        prefs().edit().clear().apply()
    }

    @Suppress("unused")
    private fun nativeStorageKeys(): String = prefs().all.keys.joinToString("\n")

    // ------------------------------------------------------------- Input

    @Suppress("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (handle == 0L) return false
        val density = resources.displayMetrics.density

        val action = when (event.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> 0
            MotionEvent.ACTION_MOVE -> 1
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> 2
            MotionEvent.ACTION_CANCEL -> 3
            else -> return false
        }

        val consumed = nPointer(
            handle, event.getPointerId(0), action,
            event.x / density, event.y / density, event.eventTime,
        )
        // Claim the gesture on DOWN when JS hit something, otherwise a parent
        // scroll container steals every subsequent move.
        if (action == 0 && consumed) parent?.requestDisallowInterceptTouchEvent(true)
        if (action == 2 || action == 3) parent?.requestDisallowInterceptTouchEvent(false)

        // Native decides focus on tap; mirror the resulting IME state here.
        if (action == 2 && imeInputType != null && !onCheckIsTextEditor()) hideIme()

        scheduleFrame()
        return consumed || action == 0
    }

    /*
     * Key events arrive by two different routes and both have to work: the
     * soft keyboard goes through InputConnection, while hardware keyboards
     * and injected events (adb, accessibility tools) come through here.
     */
    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (handle == 0L) return super.onKeyDown(keyCode, event)

        // Let JS see the key first; a handler may preventDefault.
        val consumedByJs = nKey(handle, keyCode, event.metaState, true,
                               event.unicodeChar.takeIf { it != 0 }
                                   ?.toChar()?.toString() ?: "")

        if (imeInputType != null) {
            when (keyCode) {
                KeyEvent.KEYCODE_DEL -> { nImeDelete(handle, 1, 0); afterEdit(); return true }
                KeyEvent.KEYCODE_FORWARD_DEL -> { nImeDelete(handle, 0, 1); afterEdit(); return true }
                KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_NUMPAD_ENTER -> { hideIme(); return true }
                KeyEvent.KEYCODE_ESCAPE -> { hideIme(); return true }
                else -> {
                    val ch = event.unicodeChar
                    if (ch != 0) {
                        nImeCommit(handle, ch.toChar().toString())
                        afterEdit()
                        return true
                    }
                }
            }
        }
        return consumedByJs || super.onKeyDown(keyCode, event)
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        if (handle == 0L) return super.onKeyUp(keyCode, event)
        val consumed = nKey(handle, keyCode, event.metaState, false, "")
        return consumed || super.onKeyUp(keyCode, event)
    }

    private fun afterEdit() {
        invalidate()
        scheduleFrame()
    }

    // ------------------------------------------------------- State saving

    override fun onSaveInstanceState(): Parcelable {
        val bundle = Bundle()
        bundle.putParcelable(KEY_SUPER, super.onSaveInstanceState())
        if (handle != 0L) nSaveState(handle)?.let { bundle.putByteArray(KEY_JS, it) }
        bundle.putString(KEY_OPEN, open)
        return bundle
    }

    override fun onRestoreInstanceState(state: Parcelable?) {
        if (state !is Bundle) { super.onRestoreInstanceState(state); return }
        @Suppress("DEPRECATION")
        super.onRestoreInstanceState(
            if (Build.VERSION.SDK_INT >= 33)
                state.getParcelable(KEY_SUPER, Parcelable::class.java)
            else state.getParcelable(KEY_SUPER)
        )
        state.getString(KEY_OPEN)?.let { open = it }
        if (handle != 0L) state.getByteArray(KEY_JS)?.let { nRestoreState(handle, it) }
    }

    // --------------------------------------------------- Lifecycle owner

    override fun onPause(owner: LifecycleOwner) {
        if (handle != 0L) nSetActive(handle, false)
    }

    override fun onResume(owner: LifecycleOwner) {
        if (handle != 0L) {
            nSetActive(handle, true)
            scheduleFrame()
        }
    }

    override fun onDestroy(owner: LifecycleOwner) = release()

    /** Frees the native runtime. Safe to call twice. */
    fun release() {
        if (handle == 0L) return
        inFlight.values.forEach { it.cancel() }
        inFlight.clear()
        images.clear()
        val h = handle
        handle = 0L
        nDestroy(h)
    }

    // ------------------------------------------------------- Frame pump

    private fun scheduleFrame() {
        if (handle == 0L || pumpScheduled) return
        pumpScheduled = true
        mainHandler.post {
            pumpScheduled = false
            if (handle == 0L) return@post
            val nextDelay = nPump(handle)
            if (nNeedsFrame(handle)) invalidate()
            // A pending timer needs a wake-up even if nothing is animating.
            if (nextDelay >= 0) {
                mainHandler.postDelayed({ scheduleFrame() }, nextDelay.coerceAtLeast(1))
            }
        }
    }

    private fun applyPlacedViews(density: Float) {
        if (renderer.placedViews.isEmpty() && childCount == 0) return
        var needsLayout = false
        for (placed in renderer.placedViews) {
            val child = nativeViews[placed.viewId] ?: continue
            val lp = child.layoutParams as? NativeViewLayoutParams ?: continue
            val l = (placed.left * density).toInt()
            val t = (placed.top * density).toInt()
            val r = (placed.right * density).toInt()
            val b = (placed.bottom * density).toInt()
            if (lp.frameLeft != l || lp.frameTop != t ||
                lp.frameRight != r || lp.frameBottom != b) {
                lp.frameLeft = l; lp.frameTop = t
                lp.frameRight = r; lp.frameBottom = b
                child.measure(
                    MeasureSpec.makeMeasureSpec(r - l, MeasureSpec.EXACTLY),
                    MeasureSpec.makeMeasureSpec(b - t, MeasureSpec.EXACTLY),
                )
                needsLayout = true
            }
        }
        if (needsLayout) requestLayout()
    }

    private class NativeViewLayoutParams : LayoutParams(WRAP_CONTENT, WRAP_CONTENT) {
        var frameLeft = 0
        var frameTop = 0
        var frameRight = 0
        var frameBottom = 0
    }

    // ------------------------------------------------ Native callbacks
    // Everything below is invoked from C. Names and signatures must match
    // android_host.c; changing one without the other fails at runtime, not
    // at compile time.

    @Suppress("unused")
    private fun nativeInvalidate() {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            invalidate()
            scheduleFrame()
        } else {
            postInvalidate()
        }
    }

    @Suppress("unused")
    private fun nativeHttpRequest(reqId: Long, url: String, method: String, body: ByteArray?) {
        val request = try {
            Request.Builder()
                .url(url)
                .method(method, body?.toRequestBody())
                .build()
        } catch (e: Exception) {
            deliverHttp(reqId, 0, null, e.message ?: "bad url")
            return
        }

        val call = http.newCall(request)
        inFlight[reqId] = call
        call.enqueue(object : Callback {
            override fun onFailure(call: Call, e: IOException) {
                inFlight.remove(reqId)
                deliverHttp(reqId, 0, null, e.message ?: "network error")
            }

            override fun onResponse(call: Call, response: Response) {
                inFlight.remove(reqId)
                response.use {
                    val bytes = runCatching { it.body?.bytes() }.getOrNull()
                    deliverHttp(reqId, it.code, bytes, null)
                }
            }
        })
    }

    private fun deliverHttp(reqId: Long, status: Int, body: ByteArray?, error: String?) {
        // The runtime is single-threaded; delivery has to hop back to it.
        mainHandler.post {
            if (handle == 0L) return@post
            nDeliverHttp(handle, reqId, status, body, error)
            invalidate()
            scheduleFrame()
        }
    }

    @Suppress("unused")
    private fun nativeHttpCancel(reqId: Long) {
        inFlight.remove(reqId)?.cancel()
    }

    @Suppress("unused")
    private fun nativeResolveFont(family: String, sizePx: Float, weight: Int,
                                  italic: Boolean): Int =
        fonts.resolve(family, sizePx, weight, italic)

    @Suppress("unused")
    private fun nativeMeasureText(fontId: Int, text: String, out: FloatArray) {
        val paint = fonts.paintFor(fontId)
        val fm = paint.fontMetrics
        // Paints are sized in CSS px, so these come back in CSS px already.
        out[0] = paint.measureText(text)
        out[1] = fm.ascent
        out[2] = fm.descent
        out[3] = fm.descent - fm.ascent + fm.leading
    }

    @Suppress("unused")
    private fun nativeBreakText(fontId: Int, text: String, maxWidthCss: Float,
                                out: FloatArray): Int {
        val paint = fonts.paintFor(fontId)
        val measured = FloatArray(1)
        val chars = paint.breakText(text, true, maxWidthCss, measured)
        out[0] = measured[0]
        // breakText counts UTF-16 chars; native indexes UTF-8 bytes.
        return if (chars >= text.length) text.toByteArray(Charsets.UTF_8).size
               else text.substring(0, chars).toByteArray(Charsets.UTF_8).size
    }

    @Suppress("unused")
    private fun nativeModuleCall(callId: Long, moduleName: String, method: String,
                                 argsJson: String) {
        val module = modules[moduleName]
        if (module == null) {
            settleCall(callId, null, "no such native module: $moduleName")
            return
        }

        val policy = modulePolicies[moduleName] ?: ModulePolicy.OPEN
        if (!policy.permits(loadedOrigin)) {
            settleCall(callId, null,
                "origin ${loadedOrigin ?: "(none)"} is not allowed to call $moduleName")
            return
        }

        val needed = module.permissionsFor(method).filter { permission ->
            ContextCompat.checkSelfPermission(context, permission) !=
                PackageManager.PERMISSION_GRANTED
        }
        if (needed.isNotEmpty()) {
            val requester = permissionRequester
            if (requester == null) {
                settleCall(callId, null,
                    "$moduleName.$method needs ${needed.joinToString()} but no " +
                    "PermissionRequester is set on the view")
                return
            }
            // Ask, then run the call only if the user actually said yes.
            requester.request(needed) { granted ->
                if (granted) dispatchModuleCall(callId, module, method, argsJson)
                else settleCall(callId, null,
                    "permission denied: ${needed.joinToString()}")
            }
            return
        }

        dispatchModuleCall(callId, module, method, argsJson)
    }

    private fun dispatchModuleCall(callId: Long, module: NativeModule,
                                   method: String, argsJson: String) {
        val args = runCatching { JSONArray(argsJson) }.getOrDefault(JSONArray())
        val responder = object : Responder {
            private var settled = false
            override fun resolve(value: Any?) {
                if (settled) return
                settled = true
                settleCall(callId, JSONObject.wrap(value)?.toString() ?: "null", null)
            }
            override fun reject(message: String) {
                if (settled) return
                settled = true
                settleCall(callId, null, message)
            }
        }
        // Modules run off the UI thread so a slow one cannot drop a frame.
        ioExecutor.execute {
            try {
                module.call(method, args, responder)
            } catch (e: Throwable) {
                responder.reject(e.message ?: e.javaClass.simpleName)
            }
        }
    }

    private fun settleCall(callId: Long, result: String?, error: String?) {
        mainHandler.post {
            if (handle == 0L) return@post
            nSettleCall(handle, callId, result, error)
            scheduleFrame()
        }
    }

    @Suppress("unused")
    private fun nativeImageRequest(imageId: Int, url: String) {
        // Decoding happens off the UI thread; only the size hand-back and the
        // relayout it triggers come back to it.
        ioExecutor.execute {
            val bytes = runCatching {
                if (url.startsWith("data:")) decodeDataUrl(url)
                else http.newCall(Request.Builder().url(url).build())
                    .execute().use { it.body?.bytes() }
            }.getOrNull()

            val bitmap = bytes?.let {
                runCatching { BitmapFactory.decodeByteArray(it, 0, it.size) }.getOrNull()
            }

            mainHandler.post {
                if (handle == 0L) return@post
                if (bitmap != null) {
                    images[imageId] = bitmap
                    nDeliverImage(handle, imageId, bitmap.width.toFloat(),
                                  bitmap.height.toFloat(), true)
                } else {
                    nDeliverImage(handle, imageId, 0f, 0f, false)
                }
                invalidate()
                scheduleFrame()
            }
        }
    }

    private fun decodeDataUrl(url: String): ByteArray? {
        val comma = url.indexOf(',')
        if (comma < 0) return null
        val meta = url.substring(5, comma)
        val payload = url.substring(comma + 1)
        return if (meta.endsWith(";base64")) {
            runCatching { android.util.Base64.decode(payload, android.util.Base64.DEFAULT) }
                .getOrNull()
        } else {
            payload.toByteArray()
        }
    }

    @Suppress("unused")
    private fun nativeImageRelease(imageId: Int) {
        images.remove(imageId)
    }

    @Suppress("unused")
    private fun nativeViewCreate(type: String, propsJson: String): Int {
        val factory = nativeViewFactories[type] ?: return 0
        val view = factory(context)
        val id = nextNativeViewId++
        view.layoutParams = NativeViewLayoutParams()
        nativeViews[id] = view
        addView(view)
        return id
    }

    @Suppress("unused")
    private fun nativeViewUpdate(id: Int, propsJson: String) {
        // Props are the host's business; a subclass overrides this by
        // registering a factory that returns a View which reads them.
    }

    @Suppress("unused")
    private fun nativeViewDestroy(id: Int) {
        nativeViews.remove(id)?.let { removeView(it) }
    }

    @Suppress("unused")
    private fun nativeCacheGet(key: String): ByteArray? {
        val f = File(cacheDir(), key.hashCode().toString())
        return if (f.exists()) runCatching { f.readBytes() }.getOrNull() else null
    }

    @Suppress("unused")
    private fun nativeCachePut(key: String, data: ByteArray) {
        runCatching { File(cacheDir(), key.hashCode().toString()).writeBytes(data) }
    }

    private fun cacheDir(): File =
        File(context.cacheDir, "jsrv").apply { mkdirs() }

    // ------------------------------------------------------------ Setup

    private fun installRuntimeLayer() {
        // Handed over once. Native keeps a copy and re-evaluates it after
        // each navigation, since navigation discards the JS context.
        val source = context.assets.open(RUNTIME_ASSET).bufferedReader().use { it.readText() }
        val error = nSetRuntimeLayer(handle, source, RUNTIME_ASSET)
        if (error != null) onScriptError("runtime layer failed to load: $error", null)
    }

    private fun createHttpClient(): OkHttpClient = OkHttpClient.Builder()
        .addInterceptor { chain ->
            // Servers content-negotiate on this. Without a mobile UA, sites
            // serve their desktop or no-JS fallback — which is usually older,
            // table-and-float markup that is harder to render than the
            // modern flexbox page they would have sent a phone.
            val request = chain.request()
            chain.proceed(
                if (request.header("User-Agent") != null) request
                else request.newBuilder().header("User-Agent", userAgent).build()
            )
        }
        .build()

    // ----------------------------------------------------------- Native

    private external fun nCreate(density: Float, fontScale: Float, dark: Boolean,
                                 rtl: Boolean, route: String): Long
    private external fun nDestroy(handle: Long)
    private external fun nLoadUrl(handle: Long, url: String): Int
    private external fun nLoadHtml(handle: Long, html: String, base: String): Int
    private external fun nOpen(handle: Long, route: String): Int
    private external fun nResize(handle: Long, w: Float, h: Float)
    private external fun nSetDarkMode(handle: Long, dark: Boolean)
    private external fun nSetActive(handle: Long, active: Boolean)
    private external fun nMeasure(handle: Long, maxW: Float, maxH: Float, out: FloatArray)
    private external fun nProduceFrame(handle: Long, outMeta: LongArray): Array<Any?>?
    private external fun nNeedsFrame(handle: Long): Boolean
    private external fun nPump(handle: Long): Long
    private external fun nPointer(handle: Long, pointerId: Int, action: Int,
                                  x: Float, y: Float, timeMs: Long): Boolean
    private external fun nKey(handle: Long, keyCode: Int, meta: Int,
                              down: Boolean, chars: String): Boolean
    private external fun nBack(handle: Long): Boolean
    private external fun nDeliverHttp(handle: Long, reqId: Long, status: Int,
                                      body: ByteArray?, error: String?)
    private external fun nSettleCall(handle: Long, callId: Long,
                                     result: String?, error: String?)
    private external fun nDeliverImage(handle: Long, imageId: Int, width: Float,
                                       height: Float, ok: Boolean)
    private external fun nEmit(handle: Long, name: String, payload: String)
    private external fun nSetUserAgent(handle: Long, ua: String)
    private external fun nSetRuntimeLayer(handle: Long, source: String, name: String): String?
    private external fun nCanGoBack(handle: Long): Boolean
    private external fun nCanGoForward(handle: Long): Boolean
    private external fun nHistoryLength(handle: Long): Int
    private external fun nCurrentUrl(handle: Long): String?
    private external fun nGoBack(handle: Long): Boolean
    private external fun nGoForward(handle: Long): Boolean
    private external fun nReload(handle: Long): Boolean
    private external fun nGoBackOrRoute(handle: Long): Boolean
    private external fun nImeCommit(handle: Long, text: String)
    private external fun nImeCompose(handle: Long, text: String)
    private external fun nImeDelete(handle: Long, before: Int, after: Int)
    private external fun nFocusedText(handle: Long): String?
    private external fun nClearFocus(handle: Long): Boolean
    private external fun nSaveState(handle: Long): ByteArray?
    private external fun nRestoreState(handle: Long, data: ByteArray)

    companion object {
        private const val TAG = "JsRenderView"
        private const val VERSION = "0.1"
        private const val RUNTIME_ASSET = "jsrv-runtime.js"
        private const val KEY_SUPER = "jsrv:super"
        private const val KEY_JS = "jsrv:state"
        private const val KEY_OPEN = "jsrv:open"

        init {
            System.loadLibrary("jsrv")
        }

        @JvmStatic
        external fun nVersion(): String

        /** SDK version reported by the native library. */
        @JvmStatic
        val version: String get() = nVersion()
    }
}
