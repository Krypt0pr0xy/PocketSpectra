// SPDX-License-Identifier: GPL-2.0-or-later
package android.graphics

import org.jetbrains.skia.Font
import org.jetbrains.skia.FontMgr
import org.jetbrains.skia.FontStyle
import org.jetbrains.skia.PaintMode
import org.jetbrains.skia.PaintStrokeCap
import org.jetbrains.skia.PathEffect

object Color {
    const val BLACK = -0x1000000
    const val WHITE = -0x1
    const val TRANSPARENT = 0
    @JvmStatic fun argb(a: Int, r: Int, g: Int, b: Int) = (a shl 24) or (r shl 16) or (g shl 8) or b
    @JvmStatic fun rgb(r: Int, g: Int, b: Int) = argb(255, r, g, b)
    @JvmStatic fun red(c: Int) = (c shr 16) and 255
    @JvmStatic fun green(c: Int) = (c shr 8) and 255
    @JvmStatic fun blue(c: Int) = c and 255
    @JvmStatic fun alpha(c: Int) = (c ushr 24) and 255
    /** Relative luminance (sRGB), as Android computes it. */
    @JvmStatic fun luminance(c: Int): Float {
        fun lin(v: Int): Double { val s = v / 255.0; return if (s <= 0.04045) s / 12.92 else Math.pow((s + 0.055) / 1.055, 2.4) }
        return (0.2126 * lin(red(c)) + 0.7152 * lin(green(c)) + 0.0722 * lin(blue(c))).toFloat()
    }
}

class Point(@JvmField var x: Int = 0, @JvmField var y: Int = 0) { fun set(x: Int, y: Int) { this.x = x; this.y = y } }
class PointF(@JvmField var x: Float = 0f, @JvmField var y: Float = 0f)
class Rect(@JvmField var left: Int = 0, @JvmField var top: Int = 0, @JvmField var right: Int = 0, @JvmField var bottom: Int = 0) {
    fun width() = right - left
    fun height() = bottom - top
}
class RectF(@JvmField var left: Float = 0f, @JvmField var top: Float = 0f, @JvmField var right: Float = 0f, @JvmField var bottom: Float = 0f)

open class PathEffectA internal constructor(internal val skia: PathEffect)
class DashPathEffect(intervals: FloatArray, phase: Float) : PathEffectA(PathEffect.makeDash(intervals, phase))

class Paint(flags: Int = 0) {
    enum class Style { FILL, STROKE, FILL_AND_STROKE }
    enum class Cap { BUTT, ROUND, SQUARE }
    enum class Align { LEFT, CENTER, RIGHT }
    enum class Join { MITER, ROUND, BEVEL }

    var color: Int = Color.BLACK
    var style: Style = Style.FILL
    var strokeWidth: Float = 0f
    var strokeCap: Cap = Cap.BUTT
    var strokeJoin: Join = Join.MITER
    var textSize: Float = 12f
    var isFakeBoldText: Boolean = false
    var isAntiAlias: Boolean = flags and ANTI_ALIAS_FLAG != 0
    var alpha: Int
        get() = Color.alpha(color)
        set(v) { color = (color and 0xFFFFFF) or (v.coerceIn(0, 255) shl 24) }
    var textAlign: Align = Align.LEFT
    var pathEffect: PathEffectA? = null

    internal fun skia(): org.jetbrains.skia.Paint = org.jetbrains.skia.Paint().also {
        it.color = color
        it.mode = when (style) { Style.FILL -> PaintMode.FILL; Style.STROKE -> PaintMode.STROKE; Style.FILL_AND_STROKE -> PaintMode.STROKE_AND_FILL }
        it.strokeWidth = strokeWidth
        it.strokeCap = when (strokeCap) { Cap.BUTT -> PaintStrokeCap.BUTT; Cap.ROUND -> PaintStrokeCap.ROUND; Cap.SQUARE -> PaintStrokeCap.SQUARE }
        it.strokeJoin = when (strokeJoin) { Join.MITER -> org.jetbrains.skia.PaintStrokeJoin.MITER; Join.ROUND -> org.jetbrains.skia.PaintStrokeJoin.ROUND; Join.BEVEL -> org.jetbrains.skia.PaintStrokeJoin.BEVEL }
        it.isAntiAlias = isAntiAlias
        it.pathEffect = pathEffect?.skia
    }

    internal fun font(): Font = Font(if (isFakeBoldText) bold else regular, textSize)
    fun measureText(s: String): Float = font().measureTextWidth(s)

    companion object {
        const val ANTI_ALIAS_FLAG = 1
        private val regular by lazy { FontMgr.default.matchFamilyStyle(null, FontStyle.NORMAL) }
        private val bold by lazy { FontMgr.default.matchFamilyStyle(null, FontStyle.BOLD) }
    }
}

class Path {
    internal val skia = org.jetbrains.skia.Path()
    fun moveTo(x: Float, y: Float) { skia.moveTo(x, y) }
    fun lineTo(x: Float, y: Float) { skia.lineTo(x, y) }
    fun close() { skia.closePath() }
    fun reset() { skia.reset() }
}

/** Drawing on a Skia canvas (map layers), or on a [Bitmap] (only [drawBitmap] there). */
class Canvas private constructor(internal val skia: org.jetbrains.skia.Canvas?, private val target: Bitmap?) {
    constructor(target: Bitmap) : this(null, target)
    constructor(skia: org.jetbrains.skia.Canvas) : this(skia, null)

    fun drawPath(p: Path, paint: Paint) { skia?.drawPath(p.skia, paint.skia()) }
    fun drawLine(x0: Float, y0: Float, x1: Float, y1: Float, paint: Paint) { skia?.drawLine(x0, y0, x1, y1, paint.skia()) }
    fun drawRect(l: Float, t: Float, r: Float, b: Float, paint: Paint) { skia?.drawRect(org.jetbrains.skia.Rect.makeLTRB(l, t, r, b), paint.skia()) }
    fun drawCircle(x: Float, y: Float, r: Float, paint: Paint) { skia?.drawCircle(x, y, r, paint.skia()) }
    fun drawText(s: String, x: Float, y: Float, paint: Paint) {
        val c = skia ?: return
        val f = paint.font()
        val dx = when (paint.textAlign) { Paint.Align.LEFT -> 0f; Paint.Align.CENTER -> f.measureTextWidth(s) / 2; Paint.Align.RIGHT -> f.measureTextWidth(s) }
        c.drawString(s, x - dx, y, f, paint.skia())
    }
    fun save(): Int = skia?.save() ?: 0
    fun restore() { skia?.restore() }
    fun translate(x: Float, y: Float) { skia?.translate(x, y) }
    fun rotate(deg: Float) { skia?.rotate(deg) }
    fun scale(x: Float, y: Float) { skia?.scale(x, y) }

    /** Copies (nearest neighbour) the [src] part of [b] onto [dst] of the target bitmap. */
    fun drawBitmap(b: Bitmap, src: Rect?, dst: Rect, paint: Paint?) {
        val t = target ?: return
        val s = src ?: Rect(0, 0, b.width, b.height)
        val dw = dst.width(); val dh = dst.height()
        if (dw <= 0 || dh <= 0 || s.width() <= 0 || s.height() <= 0) return
        for (y in 0 until dh) {
            val ty = dst.top + y
            if (ty < 0 || ty >= t.height) continue
            val sy = s.top + y * s.height() / dh
            if (sy < 0 || sy >= b.height) continue
            for (x in 0 until dw) {
                val tx = dst.left + x
                if (tx < 0 || tx >= t.width) continue
                val sx = s.left + x * s.width() / dw
                if (sx < 0 || sx >= b.width) continue
                t.px[ty * t.width + tx] = b.px[sy * b.width + sx]
            }
        }
        t.sync()
    }
}
