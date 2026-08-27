package dev.jsrv.demo

import android.os.Bundle
import android.view.View
import android.widget.TextView
import androidx.activity.OnBackPressedCallback
import androidx.activity.enableEdgeToEdge
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updatePadding
import com.google.android.material.button.MaterialButton
import com.google.android.material.chip.Chip
import dev.jsrv.JsRenderView
import dev.jsrv.ModulePolicy
import dev.jsrv.NativeModule
import dev.jsrv.Responder
import org.json.JSONArray
import org.json.JSONObject

/**
 * The middle third of this screen is a JavaScript document; the thirds
 * above and below are ordinary Material views. They are all in one view
 * hierarchy and one layout pass — which is the thing a WebView cannot do,
 * since it owns its own surface and cannot participate in the parent's
 * measurement or clipping.
 */
class MainActivity : AppCompatActivity() {

    private lateinit var jsView: JsRenderView

    override fun onCreate(savedInstanceState: Bundle?) {
        // Android 15 draws behind the bars whether or not you ask, so the
        // content has to inset itself rather than assume a safe area.
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        val rootColumn = findViewById<View>(R.id.rootColumn)
        ViewCompat.setOnApplyWindowInsetsListener(rootColumn) { v, insets ->
            val bars = insets.getInsets(
                WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout()
            )
            v.updatePadding(top = bars.top + 12, bottom = bars.bottom + 12)
            insets
        }

        jsView = findViewById(R.id.jsView)
        val status = findViewById<TextView>(R.id.status)

        jsView.registerModule(
            DeviceModule(),
            // Scoped: only a document served from our own origin may call
            // this. A page google.com serves cannot.
            ModulePolicy(allowedOrigins = setOf("https://demo.local")),
        )
        lifecycle.addObserver(jsView)

        val url = intent.getStringExtra("url") ?: DEFAULT_URL
        if (intent.getStringExtra("local") != null) loadLocal() else jsView.load(url)

        findViewById<TextView>(R.id.status).text = "history: ${jsView.history.size} entry"

        findViewById<Chip>(R.id.chipHome).setOnClickListener {
            jsView.load(DEFAULT_URL)
            status.text = "loading google.com"
        }
        findViewById<Chip>(R.id.chipImages).setOnClickListener {
            jsView.load("https://www.google.com/imghp")
            status.text = "loading /imghp"
        }
        findViewById<MaterialButton>(R.id.btnBack).setOnClickListener {
            status.text = if (jsView.goBack()) "back → ${jsView.currentUrl}"
                          else "nothing to go back to"
        }
        findViewById<MaterialButton>(R.id.btnReload).setOnClickListener {
            // Reload replaces the document rather than stacking another copy.
            jsView.reload()
            status.text = "reloaded ${jsView.currentUrl}"
        }
        findViewById<MaterialButton>(R.id.btnLocal).setOnClickListener {
            loadLocal()
            status.text = "local page: keyboard, storage, native bridge"
        }

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                // Page router first, then document history, then the Activity.
                if (!jsView.goBackOrRoute()) {
                    isEnabled = false
                    onBackPressedDispatcher.onBackPressed()
                    isEnabled = true
                }
            }
        })
    }

    private fun loadLocal() {
        val html = assets.open("demo-app.html").bufferedReader().use { it.readText() }
        jsView.loadHtml(html, "https://demo.local/index.html")
    }

    /** The only route JS has to Android APIs: a typed, scoped module. */
    private inner class DeviceModule : NativeModule {
        override val name = "device"

        override fun call(method: String, args: JSONArray, responder: Responder) {
            when (method) {
                "info" -> responder.resolve(JSONObject().apply {
                    put("model", android.os.Build.MODEL)
                    put("sdk", android.os.Build.VERSION.SDK_INT)
                    put("manufacturer", android.os.Build.MANUFACTURER)
                })
                "toast" -> {
                    val text = args.optString(0, "")
                    runOnUiThread {
                        android.widget.Toast.makeText(
                            this@MainActivity, text, android.widget.Toast.LENGTH_SHORT
                        ).show()
                    }
                    responder.resolve(null)
                }
                else -> responder.reject("unknown method: $method")
            }
        }
    }

    private companion object {
        const val DEFAULT_URL = "https://www.google.com"
    }
}
