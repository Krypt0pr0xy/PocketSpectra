// SPDX-License-Identifier: GPL-2.0-or-later
package android.content

import java.io.File
import java.util.Properties

/**
 * Preferences in a properties file; every value is stored with a type letter so getInt and
 * getString see what was put. commit() writes at once; apply() changes the values in memory and
 * writes the file a moment later, once for all changes of that time (the radio stores the
 * frequency on every tuning step), at the latest when the program ends.
 */
interface SharedPreferences {
    fun getString(key: String, def: String?): String?
    fun getInt(key: String, def: Int): Int
    fun getLong(key: String, def: Long): Long
    fun getFloat(key: String, def: Float): Float
    fun getBoolean(key: String, def: Boolean): Boolean
    fun getStringSet(key: String, def: Set<String>?): Set<String>?
    fun contains(key: String): Boolean
    val all: Map<String, *>
    fun edit(): Editor

    interface Editor {
        fun putString(key: String, v: String?): Editor
        fun putInt(key: String, v: Int): Editor
        fun putLong(key: String, v: Long): Editor
        fun putFloat(key: String, v: Float): Editor
        fun putBoolean(key: String, v: Boolean): Editor
        fun putStringSet(key: String, v: Set<String>?): Editor
        fun remove(key: String): Editor
        fun clear(): Editor
        fun apply()
        fun commit(): Boolean
    }
}

internal class FilePreferences(private val file: File, private val delayMs: Long = 500) : SharedPreferences {
    private val map = LinkedHashMap<String, Any>()
    private var dirty = false
    private var scheduled = false

    /** How often the file was written (tests). */
    @Volatile var writes = 0
        private set

    companion object {
        private val writer = java.util.concurrent.Executors.newSingleThreadScheduledExecutor { r -> Thread(r, "prefs-writer").apply { isDaemon = true } }
        private val open = java.util.concurrent.CopyOnWriteArrayList<FilePreferences>()
        @Volatile private var closing = false

        init {
            // what apply() has not written yet; from here on every apply() writes at once (other
            // shutdown hooks may still store something)
            Runtime.getRuntime().addShutdownHook(Thread({ closing = true; open.forEach { it.flush() } }, "prefs-flush"))
        }
    }

    init {
        if (file.exists()) {
            val p = Properties()
            file.inputStream().use { p.load(it) }
            for (k in p.stringPropertyNames()) {
                val raw = p.getProperty(k)
                if (raw.length < 2 || raw[1] != ':') continue
                val v = raw.substring(2)
                // a value that cannot be read (edited by hand, or a file two programs wrote) is
                // left out and gets its default; it must not stop the start
                runCatching<Any> {
                    when (raw[0]) {
                        'i' -> v.toInt(); 'l' -> v.toLong(); 'f' -> v.toFloat(); 'b' -> v.toBoolean()
                        'S' -> if (v.isEmpty()) emptySet<String>() else v.split('\u001f').toSet()
                        else -> v
                    }
                }.onSuccess { map[k] = it }
            }
        }
        open += this
    }

    @Synchronized override fun getString(key: String, def: String?) = map[key] as? String ?: def
    @Synchronized override fun getInt(key: String, def: Int) = (map[key] as? Number)?.toInt() ?: def
    @Synchronized override fun getLong(key: String, def: Long) = (map[key] as? Number)?.toLong() ?: def
    @Synchronized override fun getFloat(key: String, def: Float) = (map[key] as? Number)?.toFloat() ?: def
    @Synchronized override fun getBoolean(key: String, def: Boolean) = map[key] as? Boolean ?: def
    @Suppress("UNCHECKED_CAST")
    @Synchronized override fun getStringSet(key: String, def: Set<String>?) = map[key] as? Set<String> ?: def
    @Synchronized override fun contains(key: String) = key in map
    override val all: Map<String, *> @Synchronized get() = HashMap(map)
    override fun edit(): SharedPreferences.Editor = Ed()

    /** Writes now what apply() left for later. */
    @Synchronized fun flush() {
        scheduled = false
        if (dirty) save()
    }

    @Synchronized private fun saveLater() {
        dirty = true
        if (closing || delayMs <= 0) { save(); return }
        if (scheduled) return
        scheduled = true
        writer.schedule({ runCatching { flush() } }, delayMs, java.util.concurrent.TimeUnit.MILLISECONDS)
    }

    /**
     * Writes the file. False when the new file could not take the place of the old one: the old
     * one stays, and the values stay marked for the next write (the next apply(), or the end).
     */
    @Synchronized private fun save(): Boolean {
        dirty = false
        val p = Properties()
        for ((k, v) in map) {
            p.setProperty(k, when (v) {
                is Int -> "i:$v"; is Long -> "l:$v"; is Float -> "f:$v"; is Boolean -> "b:$v"
                is Set<*> -> "S:" + v.joinToString("\u001f")
                else -> "s:$v"
            })
        }
        file.parentFile?.mkdirs()
        // an own temporary file per process: the window and a command line run with
        // --shared-settings write the same file
        val tmp = File(file.path + "." + ProcessHandle.current().pid() + ".tmp")
        tmp.outputStream().use { p.store(it, null) }
        if (!tmp.renameTo(file)) {
            tmp.delete()
            dirty = true
            System.err.println("Einstellungen nicht gespeichert: ${file.path} lässt sich nicht ersetzen")
            return false
        }
        writes++
        return true
    }

    private inner class Ed : SharedPreferences.Editor {
        private val put = LinkedHashMap<String, Any?>()
        private var clear = false
        override fun putString(key: String, v: String?) = apply { put[key] = v }
        override fun putInt(key: String, v: Int) = apply { put[key] = v }
        override fun putLong(key: String, v: Long) = apply { put[key] = v }
        override fun putFloat(key: String, v: Float) = apply { put[key] = v }
        override fun putBoolean(key: String, v: Boolean) = apply { put[key] = v }
        override fun putStringSet(key: String, v: Set<String>?) = apply { put[key] = v?.toSet() }
        override fun remove(key: String) = apply { put[key] = null }
        override fun clear() = apply { clear = true }
        override fun apply() { change { saveLater() } }
        override fun commit(): Boolean = change { save() }

        private fun <T> change(store: () -> T): T = synchronized(this@FilePreferences) {
            if (clear) map.clear()
            for ((k, v) in put) if (v == null) map.remove(k) else map[k] = v
            store()
        }
    }
}
