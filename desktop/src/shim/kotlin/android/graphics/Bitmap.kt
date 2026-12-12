// SPDX-License-Identifier: GPL-2.0-or-later
package android.graphics

import org.jetbrains.skia.ColorAlphaType
import org.jetbrains.skia.EncodedImageFormat
import org.jetbrains.skia.Image
import org.jetbrains.skia.ImageInfo
import java.io.OutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * ARGB image as the app uses it: pixels kept in an IntArray (Android's ARGB_8888 order) and
 * mirrored into a Skia bitmap, which [asImageBitmap] hands to Compose; so a waterfall that
 * changes the pixels is seen by the image drawn from it.
 */
class Bitmap private constructor(private val w: Int, private val h: Int) {
    enum class Config { ARGB_8888, RGB_565, ALPHA_8 }
    enum class CompressFormat { PNG, JPEG, WEBP }

    internal val px = IntArray(w * h)
    internal val skia = org.jetbrains.skia.Bitmap().apply { allocPixels(ImageInfo.makeN32(w.coerceAtLeast(1), h.coerceAtLeast(1), ColorAlphaType.UNPREMUL)) }
    private val bytes = ByteBuffer.allocate(w.coerceAtLeast(1) * h.coerceAtLeast(1) * 4).order(ByteOrder.LITTLE_ENDIAN)

    val width get() = w
    val height get() = h

    /** Copies [px] into the Skia bitmap (BGRA in memory = ARGB ints little-endian). */
    internal fun sync() {
        bytes.clear()
        bytes.asIntBuffer().put(px)
        skia.installPixels(skia.imageInfo, bytes.array(), w * 4)
        skia.notifyPixelsChanged()
    }

    fun setPixels(src: IntArray, offset: Int, stride: Int, x: Int, y: Int, width: Int, height: Int) {
        for (r in 0 until height) System.arraycopy(src, offset + r * stride, px, (y + r) * w + x, width)
        sync()
    }

    fun getPixels(dst: IntArray, offset: Int, stride: Int, x: Int, y: Int, width: Int, height: Int) {
        for (r in 0 until height) System.arraycopy(px, (y + r) * w + x, dst, offset + r * stride, width)
    }

    fun setPixel(x: Int, y: Int, c: Int) { px[y * w + x] = c; sync() }
    fun getPixel(x: Int, y: Int): Int = px[y * w + x]
    fun eraseColor(c: Int) { px.fill(c); sync() }
    fun recycle() {}
    fun copy(c: Config, mutable: Boolean): Bitmap = createBitmap(px, w, h, c)

    fun compress(f: CompressFormat, quality: Int, out: OutputStream): Boolean {
        val data = Image.makeFromBitmap(skia).encodeToData(
            when (f) { CompressFormat.PNG -> EncodedImageFormat.PNG; CompressFormat.JPEG -> EncodedImageFormat.JPEG; CompressFormat.WEBP -> EncodedImageFormat.WEBP },
            quality,
        ) ?: return false
        out.write(data.bytes)
        return true
    }

    companion object {
        @JvmStatic fun createBitmap(w: Int, h: Int, c: Config): Bitmap = Bitmap(w, h).also { it.sync() }
        @JvmStatic fun createBitmap(src: IntArray, w: Int, h: Int, c: Config): Bitmap =
            Bitmap(w, h).also { System.arraycopy(src, 0, it.px, 0, w * h); it.sync() }
        @JvmStatic fun createBitmap(src: IntArray, offset: Int, stride: Int, w: Int, h: Int, c: Config): Bitmap =
            Bitmap(w, h).also { b -> for (r in 0 until h) System.arraycopy(src, offset + r * stride, b.px, r * w, w); b.sync() }

        /** Part of [src]. */
        @JvmStatic fun createBitmap(src: Bitmap, x: Int, y: Int, w: Int, h: Int): Bitmap =
            Bitmap(w, h).also { b -> for (r in 0 until h) System.arraycopy(src.px, (y + r) * src.w + x, b.px, r * w, w); b.sync() }

        /** Part of [src], turned by [m] (only multiples of 180° are needed by the app). */
        @JvmStatic fun createBitmap(src: Bitmap, x: Int, y: Int, w: Int, h: Int, m: Matrix?, filter: Boolean): Bitmap {
            val b = createBitmap(src, x, y, w, h)
            if (m != null && ((m.degrees % 360f) + 360f) % 360f == 180f) { b.px.reverse(); b.sync() }
            return b
        }

        internal fun fromSkia(img: Image): Bitmap {
            val sb = org.jetbrains.skia.Bitmap()
            sb.allocPixels(ImageInfo.makeN32(img.width, img.height, ColorAlphaType.UNPREMUL))
            img.readPixels(sb)
            val raw = sb.readPixels() ?: ByteArray(img.width * img.height * 4)
            val b = Bitmap(img.width, img.height)
            ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).asIntBuffer().get(b.px)
            b.sync()
            return b
        }
    }
}

object BitmapFactory {
    @JvmStatic fun decodeByteArray(data: ByteArray, offset: Int, length: Int): Bitmap? =
        runCatching { Bitmap.fromSkia(Image.makeFromEncoded(data.copyOfRange(offset, offset + length))) }.getOrNull()
    @JvmStatic fun decodeFile(path: String): Bitmap? =
        runCatching { val d = java.io.File(path).readBytes(); decodeByteArray(d, 0, d.size) }.getOrNull()
}

/** Only rotation, the one transformation the app uses on images. */
class Matrix {
    var degrees = 0f
    fun postRotate(d: Float): Boolean { degrees += d; return true }
    fun setRotate(d: Float) { degrees = d }
}
