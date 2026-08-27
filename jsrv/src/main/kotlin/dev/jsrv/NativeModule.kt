package dev.jsrv

import org.json.JSONArray

/**
 * A host capability exposed to JavaScript as `Native.<name>.<method>(...)`.
 *
 * This is the only route from JS to Android APIs. There is no reflection
 * bridge, deliberately: the surface a page can reach is exactly the set of
 * modules the host registered, and nothing a remote bundle does can widen
 * it. Calls are dispatched off the UI thread and answered through
 * [Responder], so a slow module can never stall a frame.
 */
interface NativeModule {
    /** The name JS sees. Must be a valid JS identifier. */
    val name: String

    /**
     * Android runtime permissions every call to this module needs. The SDK
     * checks them, requests any that are missing, and rejects the call if
     * the user declines — the module never has to.
     */
    val requiredPermissions: List<String> get() = emptyList()

    /**
     * Per-method permissions, when one method is more sensitive than the
     * rest. Defaults to [requiredPermissions].
     */
    fun permissionsFor(method: String): List<String> = requiredPermissions

    /**
     * Invoked on a background thread. Call exactly one of [Responder.resolve]
     * or [Responder.reject], on any thread, whenever the work finishes.
     */
    fun call(method: String, args: JSONArray, responder: Responder)
}

interface Responder {
    /** [value] must be JSON-encodable: JSONObject, JSONArray, String, Number, Boolean, or null. */
    fun resolve(value: Any?)
    fun reject(message: String)
}

/**
 * Who may call a module.
 *
 * The JS running in the view came off a server, so "which code is asking"
 * is a real question. An empty [allowedOrigins] means any loaded document;
 * a non-empty one means the document's origin must be in the set, checked
 * against the URL the view actually loaded rather than anything JS reports.
 */
data class ModulePolicy(
    val allowedOrigins: Set<String> = emptySet(),
) {
    fun permits(origin: String?): Boolean {
        if (allowedOrigins.isEmpty()) return true
        if (origin == null) return false
        return origin in allowedOrigins
    }

    internal companion object {
        val OPEN = ModulePolicy()
    }
}

/**
 * How the SDK asks for a runtime permission it does not have.
 *
 * A View cannot request permissions on its own — that needs an Activity or
 * a registered ActivityResultLauncher. Supply one via
 * [JsRenderView.permissionRequester]; without it, a module whose permissions
 * are missing has its calls rejected rather than silently failing deeper in.
 */
fun interface PermissionRequester {
    fun request(permissions: List<String>, onResult: (granted: Boolean) -> Unit)
}
