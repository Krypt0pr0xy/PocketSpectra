// SPDX-License-Identifier: GPL-2.0-or-later
package androidx.activity.result.contract

/** The two contracts the app uses: a permission (always granted here) and opening a file. */
sealed class ActivityResultContract<I, O>

object ActivityResultContracts {
    class RequestPermission : ActivityResultContract<String, Boolean>()
    class OpenDocument : ActivityResultContract<Array<String>, android.net.Uri?>()
}
