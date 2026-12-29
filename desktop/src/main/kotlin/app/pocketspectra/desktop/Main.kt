// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.isCtrlPressed
import androidx.compose.ui.input.key.isMetaPressed
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.Configuration
import androidx.compose.ui.platform.DesktopContext
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Window
import androidx.compose.ui.window.WindowPlacement
import androidx.compose.ui.window.application
import androidx.compose.ui.window.rememberWindowState
import app.pocketspectra.App
import app.pocketspectra.PocketSpectraApp
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.AppTheme
import app.pocketspectra.ui.PocketSpectraTheme
import kotlinx.coroutines.delay

fun main(args: Array<String>) {
    if (Cli.handles(args)) return Cli.main(args)
    // Java does not read KDE's or Xft's scaling, and only whole numbers: the rest goes into the density
    val extra = DisplayScale.extra(DisplayScale.javaScale())
    val ctx = DesktopContext.app
    if (!InstanceLock.take(android.content.Context.dataDir)) {
        PocketSpectraApp.loadLanguage(ctx)
        val text = app.pocketspectra.data.alreadyRunningText()
        System.err.println(text)
        runCatching { javax.swing.JOptionPane.showMessageDialog(null, text, "Pocket Spectra", javax.swing.JOptionPane.INFORMATION_MESSAGE) }
        kotlin.system.exitProcess(1)
    }
    PocketSpectraApp.start(ctx)
    app.pocketspectra.ReportView.impl = DesktopReportView
    app.pocketspectra.sdr.AutoRecorder.load()
    app.pocketspectra.sdr.AutoRecorder.keepAwake = SleepInhibitor::hold
    app.pocketspectra.sdr.AutoRecorder.watchAwake()
    AppTheme.load(Radio.prefs)
    AppTheme.systemDark = desktopPrefersDark()
    application {
        val (size, maximized) = startState(extra)
        val state = rememberWindowState(size = size, placement = if (maximized) WindowPlacement.Maximized else WindowPlacement.Floating)
        // own zoom on top of the desktop's scaling: Ctrl + / Ctrl - / Ctrl 0, kept for the next start
        var zoom by androidx.compose.runtime.remember { androidx.compose.runtime.mutableFloatStateOf(DisplayScale.zoom) }
        Window(
            onKeyEvent = { e ->
                val z = if (e.type == androidx.compose.ui.input.key.KeyEventType.KeyDown && (e.isCtrlPressed || e.isMetaPressed)) when (e.key) {
                    Key.Equals, Key.Plus, Key.NumPadAdd -> zoom * 1.1f
                    Key.Minus, Key.NumPadSubtract -> zoom / 1.1f
                    Key.Zero, Key.NumPad0 -> 1f
                    else -> null
                } else null
                z?.let { zoom = DisplayScale.storeZoom(it); true } ?: false
            },
            onCloseRequest = { Radio.stop(); exitApplication() },
            state = state,
            title = "Pocket Spectra",
            icon = painterResource("pocketspectra-icon.png"),
        ) {
            val base = LocalDensity.current
            CompositionLocalProvider(LocalDensity provides Density(base.density * extra.toFloat() * zoom, base.fontScale)) {
            android.content.Context.density = LocalDensity.current.density
            LaunchedEffect(Unit) { if (Radio.device.value == DeviceState.NoDevice) Radio.connect() }
            BoxWithConstraints {
                CompositionLocalProvider(LocalConfiguration provides Configuration(maxWidth.value.toInt(), maxHeight.value.toInt())) {
                    PocketSpectraTheme { App() }
                }
                ToastHost(Modifier.align(Alignment.BottomCenter))
            }
            }
        }
    }
}

/**
 * 1100 × 760 dp of the app ([extra] of them per unit of the window) on the screen the window opens
 * on (its own bounds without panels, not the area of all screens together). Where that does not fit
 * into 90 % of it (a laptop at 150 %), the window opens maximized: the desktop fits it to the screen.
 */
private fun startState(extra: Double): Pair<DpSize, Boolean> = runCatching {
    val gc = java.awt.GraphicsEnvironment.getLocalGraphicsEnvironment().defaultScreenDevice.defaultConfiguration
    val b = gc.bounds
    val i = java.awt.Toolkit.getDefaultToolkit().getScreenInsets(gc)
    val w = b.width - i.left - i.right
    val h = b.height - i.top - i.bottom
    val fits = 1100 * extra <= w * 0.9 && 760 * extra <= h * 0.9
    DpSize(minOf(1100 * extra, w * 0.9).toInt().dp, minOf(760 * extra, h * 0.9).toInt().dp) to !fits
}.getOrDefault(DpSize(1100.dp, 760.dp) to false)

/** Shows android.widget.Toast messages for 2.5 s. */
@androidx.compose.runtime.Composable
private fun ToastHost(modifier: Modifier) {
    val t by android.widget.Toast.current.collectAsState()
    LaunchedEffect(t) { if (t != null) { delay(2500); android.widget.Toast.current.value = null } }
    t?.let { (text, _) ->
        Box(modifier.padding(bottom = 96.dp).background(androidx.compose.ui.graphics.Color(0xE0303540), RoundedCornerShape(16.dp)).padding(horizontal = 16.dp, vertical = 10.dp)) {
            Text(text, color = androidx.compose.ui.graphics.Color.White)
        }
    }
}

/** GNOME/GTK dark preference (color-scheme or a "-dark" theme name); light when unknown. */
private fun desktopPrefersDark(): Boolean = runCatching {
    fun q(vararg a: String) = ProcessBuilder(*a).start().inputStream.bufferedReader().readText()
    val scheme = q("gsettings", "get", "org.gnome.desktop.interface", "color-scheme")
    scheme.contains("dark") || q("gsettings", "get", "org.gnome.desktop.interface", "gtk-theme").contains("dark", ignoreCase = true)
}.getOrDefault(false)

/** Reports on Linux: the desktop's browser opens them (and prints them to PDF). */
private object DesktopReportView : app.pocketspectra.ReportView.Impl {
    override fun open(ctx: android.content.Context, f: java.io.File) {
        runCatching { java.awt.Desktop.getDesktop().browse(f.toURI()) }
            .recoverCatching { ProcessBuilder("xdg-open", f.absolutePath).start() }
    }
    override fun share(ctx: android.content.Context, f: java.io.File) {
        runCatching { java.awt.Desktop.getDesktop().open(f.parentFile) }
            .recoverCatching { ProcessBuilder("xdg-open", f.parentFile.absolutePath).start() }
    }
    override val print: ((android.content.Context, java.io.File) -> Unit)? = null
}
