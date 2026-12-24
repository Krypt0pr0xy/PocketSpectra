// SPDX-License-Identifier: GPL-2.0-or-later
package coil.compose

import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.toComposeImageBitmap
import androidx.compose.ui.layout.ContentScale
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.jetbrains.skia.Image as SkImage

/** The largest image fetched from the network; the app's photos and thumbnails are far below. */
internal const val MAX_IMAGE_BYTES = 8 shl 20

/** Opens an https address; a redirect is followed only to a known photo host (see [httpStream]). */
private fun openHttps(address: String): java.io.InputStream =
    httpStream(address) { app.pocketspectra.sdr.photoUrlOk(it) != null } ?: throw java.io.IOException("redirect not followed")

/**
 * The bytes of [model]: a file, a file path or an https address. Plain http is not fetched
 * (Android does not allow the app cleartext traffic either), and a network answer beyond [max]
 * bytes is given up instead of read into memory whole.
 */
internal fun imageBytes(model: Any?, max: Int = MAX_IMAGE_BYTES, open: (String) -> java.io.InputStream = ::openHttps): ByteArray? = when (model) {
    is java.io.File -> model.readBytes()
    is String -> when {
        model.startsWith("https://") -> open(model).use { it.readNBytes(max + 1) }.takeIf { it.size <= max }
        model.startsWith("http://") -> null
        else -> java.io.File(model).readBytes()
    }
    else -> null
}

/** Loads an image from a file or an https address in the background, as coil's AsyncImage does. */
@Composable
fun AsyncImage(
    model: Any?,
    contentDescription: String?,
    modifier: Modifier = Modifier,
    contentScale: ContentScale = ContentScale.Fit,
    alignment: Alignment = Alignment.Center,
) {
    var img by remember(model) { mutableStateOf<ImageBitmap?>(null) }
    LaunchedEffect(model) {
        img = withContext(Dispatchers.IO) {
            runCatching {
                imageBytes(model)?.let { SkImage.makeFromEncoded(it).toComposeImageBitmap() }
            }.getOrNull()
        }
    }
    val i = img
    if (i != null) Image(i, contentDescription, modifier, alignment = alignment, contentScale = contentScale)
    else Box(modifier)
}

/**
 * The bytes at [url]. A redirect is followed by hand, at most five times and only to an address
 * [redirectOk] accepts (the aircraft photos: https on a known photo host, as for the first
 * address); null where it leads elsewhere.
 */
internal fun httpBytes(url: String, redirectOk: (String) -> Boolean): ByteArray? =
    httpStream(url, redirectOk)?.use { it.readBytes() }

/** The answer at [url] as a stream, redirects handled as for [httpBytes]; null where one leads elsewhere. */
internal fun httpStream(url: String, redirectOk: (String) -> Boolean): java.io.InputStream? {
    var at = url
    repeat(6) {
        val c = java.net.URI(at).toURL().openConnection() as java.net.HttpURLConnection
        c.instanceFollowRedirects = false
        c.setRequestProperty("User-Agent", "PocketSpectra")
        c.connectTimeout = 10000; c.readTimeout = 15000
        if (c.responseCode !in 300..399) return c.inputStream
        val next = c.getHeaderField("Location")?.let { java.net.URI(at).resolve(it).toString() }
        c.disconnect()
        if (next == null || !redirectOk(next)) return null
        at = next
    }
    return null
}
