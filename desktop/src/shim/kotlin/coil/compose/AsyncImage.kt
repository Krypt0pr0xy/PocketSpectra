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
                val bytes = when (model) {
                    is java.io.File -> model.readBytes()
                    is String -> if (model.startsWith("http")) {
                        val c = java.net.URI(model).toURL().openConnection()
                        c.setRequestProperty("User-Agent", "PocketSpectra")
                        c.connectTimeout = 10000; c.readTimeout = 15000
                        c.getInputStream().use { it.readBytes() }
                    } else java.io.File(model).readBytes()
                    else -> null
                }
                bytes?.let { SkImage.makeFromEncoded(it).toComposeImageBitmap() }
            }.getOrNull()
        }
    }
    val i = img
    if (i != null) Image(i, contentDescription, modifier, alignment = alignment, contentScale = contentScale)
    else Box(modifier)
}
