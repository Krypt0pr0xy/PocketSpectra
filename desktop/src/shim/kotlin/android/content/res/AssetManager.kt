// SPDX-License-Identifier: GPL-2.0-or-later
package android.content.res

import java.io.FileNotFoundException
import java.io.InputStream

/** The app's assets are resources on the class path (../app/src/main/assets). */
class AssetManager {
    fun open(name: String): InputStream =
        AssetManager::class.java.classLoader.getResourceAsStream(name) ?: throw FileNotFoundException(name)

    fun list(path: String): Array<String> {
        val url = AssetManager::class.java.classLoader.getResource(path) ?: return emptyArray()
        return when (url.protocol) {
            "file" -> java.io.File(url.toURI()).list() ?: emptyArray()
            "jar" -> {
                val jar = (url.openConnection() as java.net.JarURLConnection).jarFile
                val prefix = path.trimEnd('/') + "/"
                jar.entries().asSequence().map { it.name }.filter { it.startsWith(prefix) && it.length > prefix.length }
                    .map { it.removePrefix(prefix).substringBefore('/') }.distinct().toList().toTypedArray()
            }
            else -> emptyArray()
        }
    }
}

class DisplayMetrics(@JvmField val density: Float)
class Resources(val displayMetrics: DisplayMetrics)
