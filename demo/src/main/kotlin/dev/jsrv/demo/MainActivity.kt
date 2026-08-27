package dev.jsrv.demo

import android.os.Bundle
import android.view.ViewGroup
import android.widget.LinearLayout
import androidx.activity.OnBackPressedCallback
import androidx.appcompat.app.AppCompatActivity
import dev.jsrv.JsRenderView
import dev.jsrv.NativeModule
import dev.jsrv.Responder
import org.json.JSONArray
import org.json.JSONObject

class MainActivity : AppCompatActivity() {

    private lateinit var view: JsRenderView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        view = JsRenderView(this).apply {
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT,
            )
            registerModule(DeviceModule())
            open = intent.getStringExtra("open") ?: "/"
        }
        setContentView(view)
        lifecycle.addObserver(view)

        // A live site by default, so the demo exercises the whole path:
        // HTTP -> HTML -> DOM -> CSS cascade -> layout -> Canvas.
        // `-e url <other>` points it elsewhere; `-e local true` uses the
        // bundled page instead.
        val url = intent.getStringExtra("url") ?: DEFAULT_URL
        if (intent.getStringExtra("local") != null) {
            val html = assets.open("demo-app.html").bufferedReader().use { it.readText() }
            view.loadHtml(html, "https://demo.local/index.html")
        } else {
            view.load(url)
        }

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                // Let the SPA's router consume the press first.
                if (!view.dispatchBackPressed()) {
                    isEnabled = false
                    onBackPressedDispatcher.onBackPressed()
                    isEnabled = true
                }
            }
        })
    }

    private companion object {
        const val DEFAULT_URL = "https://www.google.com"
    }

    /** Example of the only route JS has to Android APIs: a typed module. */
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
}
