package dev.jsrv

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.LinearGradient
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.IntBuffer

/**
 * Replays a native display list into a hardware-accelerated [Canvas].
 *
 * The command stream and the string pool arrive as direct buffers aliasing
 * native memory, so a frame costs one JNI call and zero copies. This class
 * is the only place that knows the wire format; it must stay in step with
 * `jsrv_op` in jsrv.h.
 */
internal class DisplayListRenderer {

    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { isDither = true }
    private val rect = RectF()
    private val path = Path()
    private val radii = FloatArray(8)
    private val srcRect = Rect()
    private val matrixValues = FloatArray(9)
    private val matrix = Matrix()

    // Canvas.getMatrix() is deprecated and unavailable on a hardware canvas,
    // so the transform is tracked alongside it. Only PLACE_NATIVE_VIEW needs
    // it, but it has to stay in step with every save/restore to be right.
    private val transform = Matrix()
    // Pooled by depth: saves nest a handful deep and recur every frame, so
    // allocating a Matrix per save would be pure per-frame garbage.
    private val transformStack = ArrayList<Matrix>()
    private var transformDepth = 0

    /** Decoded text, keyed by content hash: static labels decode once, not once per frame. */
    private val textCache = HashMap<Long, String>()
    private var textCacheGeneration = 0

    /** Frames that placed a real Android child View, collected for the caller. */
    val placedViews = ArrayList<PlacedView>()

    data class PlacedView(val viewId: Int, val left: Float, val top: Float,
                          val right: Float, val bottom: Float)

    fun replay(
        canvas: Canvas,
        cmdBuffer: ByteBuffer?,
        cmdWords: Int,
        dataBuffer: ByteBuffer?,
        fonts: FontRegistry,
        images: Map<Int, Bitmap>,
    ) {
        placedViews.clear()
        if (cmdBuffer == null || cmdWords == 0) return

        val cmds: IntBuffer = cmdBuffer.order(ByteOrder.nativeOrder()).asIntBuffer()
        dataBuffer?.order(ByteOrder.nativeOrder())

        // Guard against unbounded growth on pages that churn text.
        if (textCache.size > 4096) textCache.clear()

        transform.reset()
        transformDepth = 0

        val baseSaveCount = canvas.save()
        var i = 0
        while (i < cmdWords) {
            val header = cmds.get(i)
            val op = (header ushr 24) and 0xFF
            val argc = header and 0xFFFFFF
            val a = i + 1

            when (op) {
                OP_SAVE -> { canvas.save(); pushTransform() }
                OP_RESTORE -> { canvas.restore(); popTransform() }

                OP_TRANSLATE -> {
                    val dx = f(cmds, a)
                    val dy = f(cmds, a + 1)
                    canvas.translate(dx, dy)
                    transform.preTranslate(dx, dy)
                }

                OP_CONCAT_MATRIX -> {
                    for (k in 0 until 9) matrixValues[k] = f(cmds, a + k)
                    matrix.setValues(matrixValues)
                    canvas.concat(matrix)
                    transform.preConcat(matrix)
                }

                OP_SAVE_LAYER_ALPHA -> {
                    readRect(cmds, a)
                    canvas.saveLayerAlpha(rect, cmds.get(a + 4))
                    pushTransform()
                }

                OP_CLIP_RECT -> {
                    readRect(cmds, a)
                    canvas.clipRect(rect)
                }

                OP_CLIP_RRECT -> {
                    readRect(cmds, a)
                    readRadii(cmds, a + 4)
                    path.reset()
                    path.addRoundRect(rect, radii, Path.Direction.CW)
                    canvas.clipPath(path)
                }

                OP_DRAW_RECT -> {
                    readRect(cmds, a)
                    paint.reset()
                    paint.isAntiAlias = true
                    paint.color = cmds.get(a + 4)
                    canvas.drawRect(rect, paint)
                }

                OP_DRAW_RRECT -> {
                    readRect(cmds, a)
                    readRadii(cmds, a + 4)
                    paint.reset()
                    paint.isAntiAlias = true
                    paint.color = cmds.get(a + 8)
                    drawRoundRect(canvas)
                }

                OP_DRAW_RRECT_STROKE -> {
                    readRect(cmds, a)
                    readRadii(cmds, a + 4)
                    paint.reset()
                    paint.isAntiAlias = true
                    paint.color = cmds.get(a + 8)
                    paint.style = Paint.Style.STROKE
                    paint.strokeWidth = f(cmds, a + 9)
                    drawRoundRect(canvas)
                }

                OP_DRAW_LINEAR_GRAD -> {
                    readRect(cmds, a)
                    readRadii(cmds, a + 4)
                    val x0 = f(cmds, a + 8); val y0 = f(cmds, a + 9)
                    val x1 = f(cmds, a + 10); val y1 = f(cmds, a + 11)
                    val stopCount = cmds.get(a + 12)
                    val colors = IntArray(stopCount)
                    val positions = FloatArray(stopCount)
                    for (k in 0 until stopCount) {
                        colors[k] = cmds.get(a + 13 + k * 2)
                        positions[k] = f(cmds, a + 14 + k * 2)
                    }
                    paint.reset()
                    paint.isAntiAlias = true
                    paint.shader = LinearGradient(x0, y0, x1, y1, colors, positions,
                                                  Shader.TileMode.CLAMP)
                    drawRoundRect(canvas)
                    paint.shader = null
                }

                OP_DRAW_TEXT, OP_DRAW_TEXT_RUN -> {
                    val off = cmds.get(a)
                    val len = cmds.get(a + 1)
                    val x = f(cmds, a + 2)
                    val baseline = f(cmds, a + 3)
                    val color = cmds.get(a + 4)
                    val fontId = cmds.get(a + 5)
                    val spacingPx = if (op == OP_DRAW_TEXT_RUN) f(cmds, a + 6) else 0f
                    val flags = if (op == OP_DRAW_TEXT_RUN) cmds.get(a + 7) else 0

                    val text = decodeText(dataBuffer, off, len)
                    if (text != null) {
                        val p = fonts.paintFor(fontId)
                        p.color = color
                        // Android takes letter-spacing in ems, CSS gives px.
                        p.letterSpacing = if (p.textSize > 0f) spacingPx / p.textSize else 0f
                        p.isUnderlineText = (flags and TEXT_UNDERLINE) != 0
                        p.isStrikeThruText = (flags and TEXT_STRIKE) != 0
                        canvas.drawText(text, x, baseline, p)
                    }
                }

                OP_DRAW_SHADOW -> {
                    readRect(cmds, a)
                    readRadii(cmds, a + 4)
                    val color = cmds.get(a + 8)
                    val dx = f(cmds, a + 9)
                    val dy = f(cmds, a + 10)
                    val blur = f(cmds, a + 11)
                    paint.reset()
                    paint.isAntiAlias = true
                    paint.color = color
                    // A zero blur radius throws in BlurMaskFilter; a hard
                    // offset shadow is a legal CSS value, so handle it here.
                    if (blur > 0f) {
                        paint.setShadowLayer(blur, dx, dy, color)
                        paint.color = color
                        canvas.translate(0f, 0f)
                        drawRoundRect(canvas)
                        paint.clearShadowLayer()
                    } else {
                        canvas.save()
                        canvas.translate(dx, dy)
                        drawRoundRect(canvas)
                        canvas.restore()
                    }
                }

                OP_DRAW_IMAGE -> {
                    val bitmap = images[cmds.get(a)]
                    if (bitmap != null && !bitmap.isRecycled) {
                        srcRect.set(f(cmds, a + 1).toInt(), f(cmds, a + 2).toInt(),
                                    f(cmds, a + 3).toInt(), f(cmds, a + 4).toInt())
                        rect.set(f(cmds, a + 5), f(cmds, a + 6),
                                 f(cmds, a + 7), f(cmds, a + 8))
                        paint.reset()
                        paint.isAntiAlias = true
                        paint.isFilterBitmap = true
                        paint.alpha = cmds.get(a + 9).coerceIn(0, 255)
                        canvas.drawBitmap(bitmap, srcRect, rect, paint)
                    }
                }

                OP_PLACE_NATIVE_VIEW -> {
                    readRect(cmds, a + 1)
                    // Native views live in view coordinates, so the accumulated
                    // transform has to be folded in here.
                    transform.mapRect(rect)
                    placedViews.add(PlacedView(cmds.get(a), rect.left, rect.top,
                                               rect.right, rect.bottom))
                }
            }
            i = a + argc
        }
        canvas.restoreToCount(baseSaveCount)
    }

    private fun pushTransform() {
        while (transformStack.size <= transformDepth) transformStack.add(Matrix())
        transformStack[transformDepth].set(transform)
        transformDepth++
    }

    private fun popTransform() {
        if (transformDepth == 0) return
        transformDepth--
        transform.set(transformStack[transformDepth])
    }

    private fun drawRoundRect(canvas: Canvas) {
        var uniform = true
        for (k in 1 until 8) if (radii[k] != radii[0]) { uniform = false; break }
        if (uniform) {
            if (radii[0] <= 0f) canvas.drawRect(rect, paint)
            else canvas.drawRoundRect(rect, radii[0], radii[0], paint)
        } else {
            path.reset()
            path.addRoundRect(rect, radii, Path.Direction.CW)
            canvas.drawPath(path, paint)
        }
    }

    private fun readRect(cmds: IntBuffer, at: Int) {
        rect.set(f(cmds, at), f(cmds, at + 1), f(cmds, at + 2), f(cmds, at + 3))
    }

    /** Native stores four corner radii; Path wants eight (x and y per corner). */
    private fun readRadii(cmds: IntBuffer, at: Int) {
        for (k in 0 until 4) {
            val r = f(cmds, at + k)
            radii[k * 2] = r
            radii[k * 2 + 1] = r
        }
    }

    private fun decodeText(data: ByteBuffer?, off: Int, len: Int): String? {
        if (data == null || len <= 0) return null
        if (off < 0 || off + len > data.capacity()) return null

        var hash = 1125899906842597L
        for (k in 0 until len) hash = hash * 31 + data.get(off + k)
        hash = hash * 31 + len

        textCache[hash]?.let { return it }

        val bytes = ByteArray(len)
        val dup = data.duplicate()
        dup.position(off)
        dup.get(bytes)
        val s = String(bytes, Charsets.UTF_8)
        textCache[hash] = s
        return s
    }

    private fun f(cmds: IntBuffer, at: Int): Float = Float.fromBits(cmds.get(at))

    internal companion object {
        const val OP_SAVE = 1
        const val OP_RESTORE = 2
        const val OP_TRANSLATE = 3
        const val OP_CONCAT_MATRIX = 4
        const val OP_SAVE_LAYER_ALPHA = 5
        const val OP_CLIP_RECT = 6
        const val OP_CLIP_RRECT = 7
        const val OP_DRAW_RECT = 16
        const val OP_DRAW_RRECT = 17
        const val OP_DRAW_RRECT_STROKE = 18
        const val OP_DRAW_LINEAR_GRAD = 19
        const val OP_DRAW_TEXT = 20
        const val OP_DRAW_TEXT_RUN = 21
        const val OP_DRAW_IMAGE = 22
        const val OP_DRAW_SHADOW = 23
        const val OP_PLACE_NATIVE_VIEW = 32

        const val TEXT_UNDERLINE = 1
        const val TEXT_STRIKE = 2
    }
}
