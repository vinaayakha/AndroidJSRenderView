package dev.jsrv

import android.graphics.Paint
import android.graphics.Typeface

/**
 * Maps CSS font specs to Android [Paint] objects and hands native a stable
 * integer id for each one.
 *
 * Text shaping, font fallback, emoji and bidi are all Android's job — that
 * is the whole reason the renderer asks the host to measure instead of
 * shipping FreeType and HarfBuzz.
 */
internal class FontRegistry(private var density: Float) {

    private val paints = ArrayList<Paint>()
    private val byKey = HashMap<String, Int>()

    fun setDensity(d: Float) {
        if (d == density) return
        density = d
    }

    /** Called from native on the JS thread. Returns a 1-based font id. */
    fun resolve(family: String, sizePx: Float, weight: Int, italic: Boolean): Int {
        val key = "$family|$sizePx|$weight|$italic"
        byKey[key]?.let { return it }

        val paint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.SUBPIXEL_TEXT_FLAG)
        // CSS pixels, not device pixels. onDraw applies one canvas.scale(density)
        // for the whole frame, so scaling here too would size glyphs by
        // density squared while layout still believed the CSS number.
        paint.textSize = sizePx
        paint.typeface = typefaceFor(family, weight, italic)
        // Below API 28 there is no per-weight typeface; fake-bold is the only
        // way to honour font-weight at all.
        if (weight >= 600 && android.os.Build.VERSION.SDK_INT < 28) paint.isFakeBoldText = true

        paints.add(paint)
        val id = paints.size
        byKey[key] = id
        return id
    }

    fun paintFor(id: Int): Paint =
        if (id in 1..paints.size) paints[id - 1] else fallbackPaint

    private val fallbackPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 16f }

    private fun typefaceFor(familyList: String, weight: Int, italic: Boolean): Typeface {
        // CSS gives a fallback list; take the first family Android knows.
        val base = familyList.split(',')
            .asSequence()
            .map { it.trim().trim('"', '\'') }
            .mapNotNull { mapFamily(it) }
            .firstOrNull() ?: Typeface.DEFAULT

        return if (android.os.Build.VERSION.SDK_INT >= 28) {
            Typeface.create(base, weight.coerceIn(1, 1000), italic)
        } else {
            val style = when {
                weight >= 600 && italic -> Typeface.BOLD_ITALIC
                weight >= 600 -> Typeface.BOLD
                italic -> Typeface.ITALIC
                else -> Typeface.NORMAL
            }
            Typeface.create(base, style)
        }
    }

    private fun mapFamily(name: String): Typeface? = when (name.lowercase()) {
        "", "inherit", "initial" -> null
        "sans-serif", "system-ui", "-apple-system", "helvetica", "arial",
        "roboto", "ui-sans-serif" -> Typeface.SANS_SERIF
        "serif", "georgia", "times", "times new roman", "ui-serif" -> Typeface.SERIF
        "monospace", "menlo", "consolas", "courier", "ui-monospace",
        "sf mono", "roboto mono" -> Typeface.MONOSPACE
        else -> runCatching { Typeface.create(name, Typeface.NORMAL) }
            .getOrNull()
            ?.takeIf { it != Typeface.DEFAULT }
    }
}
