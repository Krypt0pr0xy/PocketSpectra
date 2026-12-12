// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

/** Version of the Linux build. */
object BuildInfo {
    val VERSION: String by lazy { android.content.pm.PackageManager().getPackageInfo("", 0).versionName }
}
