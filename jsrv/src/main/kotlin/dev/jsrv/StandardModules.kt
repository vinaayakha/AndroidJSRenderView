package dev.jsrv

import android.Manifest
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.res.Configuration
import android.os.Build
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.widget.Toast
import androidx.core.content.ContextCompat
import org.json.JSONArray
import org.json.JSONObject

/**
 * The capabilities every app was otherwise going to hand-write.
 *
 * Device info, a toast, the clipboard and a share sheet are not app-specific
 * — re-implementing them per project is boilerplate that also multiplies the
 * chances of getting the threading or the permission check wrong. These ship
 * with the SDK and are registered by default; anything genuinely specific to
 * an app is still a [NativeModule] the host writes.
 *
 * Nothing here needs a permission except [HapticsModule], which declares it
 * and lets the standard gate handle the request.
 */
object StandardModules {

    /**
     * The set registered on every [JsRenderView] unless the host opts out.
     * Deliberately excludes anything that needs a runtime permission: those
     * should be a decision the app makes, not a default it inherits.
     */
    fun defaults(context: Context): List<NativeModule> = listOf(
        DeviceModule(context),
        ToastModule(context),
        ClipboardModule(context),
        ShareModule(context),
    )

    // ------------------------------------------------------------------

    class DeviceModule(private val context: Context) : NativeModule {
        override val name = "device"

        override fun call(method: String, args: JSONArray, responder: Responder) {
            when (method) {
                "info" -> {
                    val metrics = context.resources.displayMetrics
                    val night = context.resources.configuration.uiMode and
                        Configuration.UI_MODE_NIGHT_MASK == Configuration.UI_MODE_NIGHT_YES
                    responder.resolve(JSONObject().apply {
                        put("manufacturer", Build.MANUFACTURER)
                        put("model", Build.MODEL)
                        put("brand", Build.BRAND)
                        put("sdk", Build.VERSION.SDK_INT)
                        put("release", Build.VERSION.RELEASE)
                        put("density", metrics.density)
                        put("widthPx", metrics.widthPixels)
                        put("heightPx", metrics.heightPixels)
                        put("fontScale", context.resources.configuration.fontScale)
                        put("darkMode", night)
                        put("locale", context.resources.configuration.locales[0].toLanguageTag())
                        put("packageName", context.packageName)
                    })
                }
                else -> responder.reject("device: unknown method '$method'")
            }
        }
    }

    class ToastModule(private val context: Context) : NativeModule {
        override val name = "toast"

        override fun call(method: String, args: JSONArray, responder: Responder) {
            val text = args.optString(0, "")
            val duration = if (args.optString(1, "short") == "long")
                Toast.LENGTH_LONG else Toast.LENGTH_SHORT
            when (method) {
                "show" -> {
                    // Toast requires a looper thread; modules run on a pool.
                    android.os.Handler(android.os.Looper.getMainLooper()).post {
                        Toast.makeText(context, text, duration).show()
                    }
                    responder.resolve(null)
                }
                else -> responder.reject("toast: unknown method '$method'")
            }
        }
    }

    class ClipboardModule(private val context: Context) : NativeModule {
        override val name = "clipboard"

        private val manager: ClipboardManager?
            get() = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager

        override fun call(method: String, args: JSONArray, responder: Responder) {
            val cm = manager ?: return responder.reject("clipboard unavailable")
            when (method) {
                "writeText" -> {
                    cm.setPrimaryClip(ClipData.newPlainText("jsrv", args.optString(0, "")))
                    responder.resolve(null)
                }
                "readText" -> {
                    val clip = cm.primaryClip
                    val text = if (clip != null && clip.itemCount > 0)
                        clip.getItemAt(0).coerceToText(context).toString() else ""
                    responder.resolve(text)
                }
                else -> responder.reject("clipboard: unknown method '$method'")
            }
        }
    }

    class ShareModule(private val context: Context) : NativeModule {
        override val name = "share"

        override fun call(method: String, args: JSONArray, responder: Responder) {
            when (method) {
                "text" -> {
                    val text = args.optString(0, "")
                    val title = args.optString(1, null)
                    val send = Intent(Intent.ACTION_SEND).apply {
                        type = "text/plain"
                        putExtra(Intent.EXTRA_TEXT, text)
                        if (title != null) putExtra(Intent.EXTRA_SUBJECT, title)
                    }
                    val chooser = Intent.createChooser(send, title).apply {
                        // A View's context is often an Activity, but not always;
                        // this keeps the chooser legal either way.
                        addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    }
                    runCatching { context.startActivity(chooser) }
                        .onSuccess { responder.resolve(null) }
                        .onFailure { responder.reject(it.message ?: "share failed") }
                }
                else -> responder.reject("share: unknown method '$method'")
            }
        }
    }

    /**
     * Not registered by default: it needs VIBRATE, and a permission a page
     * did not ask for should not be granted by the SDK's defaults.
     */
    class HapticsModule(private val context: Context) : NativeModule {
        override val name = "haptics"
        override val requiredPermissions = listOf(Manifest.permission.VIBRATE)

        private val vibrator: Vibrator?
            get() = if (Build.VERSION.SDK_INT >= 31) {
                (context.getSystemService(Context.VIBRATOR_MANAGER_SERVICE)
                    as? VibratorManager)?.defaultVibrator
            } else {
                @Suppress("DEPRECATION")
                context.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator
            }

        override fun call(method: String, args: JSONArray, responder: Responder) {
            val v = vibrator ?: return responder.reject("no vibrator")
            when (method) {
                "vibrate" -> {
                    val ms = args.optLong(0, 20L).coerceIn(1L, 5_000L)
                    v.vibrate(VibrationEffect.createOneShot(ms, VibrationEffect.DEFAULT_AMPLITUDE))
                    responder.resolve(null)
                }
                else -> responder.reject("haptics: unknown method '$method'")
            }
        }
    }
}
