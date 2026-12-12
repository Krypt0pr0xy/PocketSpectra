// SPDX-License-Identifier: GPL-2.0-or-later
package android.content.pm

class PackageInfo(@JvmField val versionName: String, @JvmField val longVersionCode: Long)

class PackageManager {
    /** Version of the Linux build, from the resource the build writes (pocketspectra-version.txt). */
    fun getPackageInfo(name: String, flags: Int): PackageInfo {
        val v = PackageManager::class.java.classLoader.getResourceAsStream("pocketspectra-version.txt")?.bufferedReader()?.readText()?.trim().orEmpty()
        val name = v.substringBefore(' ').ifEmpty { "0" }
        return PackageInfo(name, v.substringAfter(' ', "0").toLongOrNull() ?: 0)
    }

    companion object {
        const val PERMISSION_GRANTED = 0
        const val PERMISSION_DENIED = -1
    }
}
