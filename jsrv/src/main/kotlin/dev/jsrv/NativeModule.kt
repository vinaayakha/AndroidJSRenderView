package dev.jsrv

import org.json.JSONArray

/**
 * A host capability exposed to JavaScript as `Native.<name>.<method>(...)`.
 *
 * Calls are dispatched off the JS thread and answered through [Responder],
 * so a slow module can never stall a frame. Registering a module is the
 * only way JS reaches Android APIs: there is no reflection escape hatch,
 * which keeps the surface exactly as wide as the host chose to make it.
 */
interface NativeModule {
    /** The name JS sees. Must be a valid JS identifier. */
    val name: String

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
