// SPDX-License-Identifier: GPL-2.0-or-later
package androidx.compose.ui.graphics

/** Android's Bitmap.asImageBitmap() for the stand-in [android.graphics.Bitmap]. */
fun android.graphics.Bitmap.asImageBitmap(): ImageBitmap = skia.asComposeImageBitmap()
