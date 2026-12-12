// SPDX-License-Identifier: GPL-2.0-or-later
package androidx.core.content

import android.content.Context
import android.content.Intent
import android.net.Uri
import java.io.File

object ContextCompat {
    fun startForegroundService(ctx: Context, i: Intent) {}
    fun checkSelfPermission(ctx: Context, p: String) = ctx.checkSelfPermission(p)
}

object FileProvider {
    fun getUriForFile(ctx: Context, authority: String, f: File): Uri = Uri.fromFile(f)
}
