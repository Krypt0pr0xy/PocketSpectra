// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import java.io.File
import java.util.concurrent.TimeUnit

/**
 * The desktop's display scaling for the window. Java scales on Linux only by GDK_SCALE (whole
 * numbers); under KDE Plasma on Wayland (CachyOS, Fedora KDE …) X11 programs are told to scale
 * themselves (Xft.dpi, kwinrc), and the window came out tiny on a laptop with 150–200 %. Found once
 * at the start. Java's own sun.java2d.uiScale takes only whole numbers on X11 (1.5 stays 1), so
 * the window applies what Java does not scale itself ([extra]) to Compose's density.
 */
internal object DisplayScale {
    /** The scale the desktop asks for, 1 when nothing says so. */
    val wanted: Double by lazy {
        (detect(System.getenv(), ::readFile, ::run) ?: 1.0).also {
            if (it != 1.0) System.err.println("Pocket Spectra: Bildschirm-Skalierung ${(it * 100).toInt()} %")
        }
    }

    private val store = java.util.prefs.Preferences.userRoot().node("app/pocketspectra/window")

    /** The user's own zoom on top of the desktop's scaling (Ctrl + / Ctrl -), 0.5 to 3. */
    val zoom: Float get() = runCatching { store.getFloat("zoom", 1f) }.getOrDefault(1f).coerceIn(0.5f, 3f)

    /** Keeps [z] (bounded, 1 when within 3 % of it) for the next start and returns it. */
    fun storeZoom(z: Float): Float {
        val v = z.coerceIn(0.5f, 3f).let { if (kotlin.math.abs(it - 1f) < 0.03f) 1f else it }
        runCatching { store.putFloat("zoom", v) }
        return v
    }

    /** What remains for Compose after Java's own scaling [javaScale] (GDK_SCALE, a whole number). */
    fun extra(javaScale: Double): Double = (wanted / javaScale.coerceAtLeast(1.0)).let { if (it < 1.05) 1.0 else it }

    /** Java's scale of the screen (1 unless GDK_SCALE or sun.java2d.uiScale set a whole number). */
    fun javaScale(): Double = runCatching {
        java.awt.GraphicsEnvironment.getLocalGraphicsEnvironment().defaultScreenDevice.defaultConfiguration.defaultTransform.scaleX
    }.getOrDefault(1.0)

    /**
     * The scale from, in this order: POCKETSPECTRA_SCALE (own choice, 1 = off), GDK_SCALE ×
     * GDK_DPI_SCALE, QT_SCALE_FACTOR, QT_SCREEN_SCALE_FACTORS, KDE's scale for X11 programs
     * (kwinrc [Xwayland] Scale), the X resource Xft.dpi / 96. Null at 100 % or when nothing says so.
     */
    fun detect(env: Map<String, String>, file: (String) -> String?, cmd: (List<String>) -> String?): Double? {
        val home = env["HOME"] ?: System.getProperty("user.home")
        val config = env["XDG_CONFIG_HOME"]?.takeIf { it.isNotBlank() } ?: "$home/.config"
        env["POCKETSPECTRA_SCALE"]?.let { v -> number(v.removeSuffix("%"))?.let { return ofFactor(if (v.endsWith("%") || it > 8) it / 100 else it) } }
        env["GDK_SCALE"]?.let(::number)?.let { g -> return ofFactor(g * (env["GDK_DPI_SCALE"]?.let(::number) ?: 1.0)) }
        env["QT_SCALE_FACTOR"]?.let(::number)?.let { return ofFactor(it) }
        env["QT_SCREEN_SCALE_FACTORS"]?.let(::screenFactors)?.let { return ofFactor(it) }
        file("$config/kwinrc")?.let { iniValue(it, "Xwayland", "Scale") }?.let(::number)?.let { return ofFactor(it) }
        cmd(listOf("xrdb", "-query"))?.let(::xftDpi)?.let { return ofFactor(it / 96.0) }
        return null
    }

    /** The largest factor in QT_SCREEN_SCALE_FACTORS ("eDP-1=1.5;HDMI-1=1" or "1.5;1"). */
    fun screenFactors(v: String): Double? =
        v.split(';').mapNotNull { number(it.substringAfter('=')) }.maxOrNull()

    /** Xft.dpi from the output of xrdb -query. */
    fun xftDpi(out: String): Double? =
        out.lineSequence().firstOrNull { it.trim().startsWith("Xft.dpi:") }?.substringAfter(':')?.let(::number)

    /** A value from an INI file such as kwinrc. */
    fun iniValue(text: String, section: String, key: String): String? {
        var inSection = false
        for (raw in text.lineSequence()) {
            val line = raw.trim()
            if (line.startsWith("[")) { inSection = line == "[$section]"; continue }
            if (inSection && line.substringBefore('=').trim() == key) return line.substringAfter('=').trim()
        }
        return null
    }

    /** A factor worth setting: 1.1 to 4 (rounded to 1/4); none at about 100 %. */
    private fun ofFactor(f: Double): Double? =
        if (f.isNaN() || f < 1.1) null else (Math.round(f.coerceAtMost(4.0) * 4) / 4.0)

    private fun number(s: String): Double? = s.trim().replace(',', '.').toDoubleOrNull()?.takeIf { it > 0 }

    private fun readFile(path: String): String? = runCatching { File(path).takeIf { it.isFile }?.readText() }.getOrNull()

    private fun run(cmd: List<String>): String? = runCatching {
        val p = ProcessBuilder(cmd).redirectErrorStream(true).start()
        if (!p.waitFor(2, TimeUnit.SECONDS)) { p.destroyForcibly(); return null }
        if (p.exitValue() != 0) null else p.inputStream.bufferedReader().readText()
    }.getOrNull()
}
