// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Android entry point: the activity. The frame of the UI (tabs, navigation, device hint) is in
 * AppUi.kt and shared with the Linux build.
 */
package app.pocketspectra


import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.material.icons.filled.Build
import androidx.compose.material.icons.filled.Radio
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.graphics.Color
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.PocketSpectraTheme

/** The only activity. Also started by Android when a stick is plugged in (USB_DEVICE_ATTACHED). */
class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        app.pocketspectra.ui.AppTheme.load(Radio.prefs)
        app.pocketspectra.ui.AppTheme.systemDark =
            (resources.configuration.uiMode and android.content.res.Configuration.UI_MODE_NIGHT_MASK) == android.content.res.Configuration.UI_MODE_NIGHT_YES
        applySystemBars()
        if (Build.VERSION.SDK_INT >= 33 &&
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) {
            requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 1)
        }
        setContent {
            // status and navigation bar icons follow the theme's brightness
            val dark = app.pocketspectra.ui.AppTheme.isDark
            androidx.compose.runtime.LaunchedEffect(dark) { applySystemBars() }
            PocketSpectraTheme { App() }
        }
    }

    private fun applySystemBars() {
        val style = if (app.pocketspectra.ui.AppTheme.isDark) androidx.activity.SystemBarStyle.dark(android.graphics.Color.TRANSPARENT)
        else androidx.activity.SystemBarStyle.light(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT)
        enableEdgeToEdge(statusBarStyle = style, navigationBarStyle = style)
    }

    /** A stick was plugged in while the app was open: connect right away. */
    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        if (intent.action == UsbManager.ACTION_USB_DEVICE_ATTACHED) Radio.connect()
    }

    /** Back in the foreground: look for a stick again if none was found before. */
    override fun onResume() {
        super.onResume()
        // only auto-connect from a clean state, otherwise the permission dialog would loop
        if (Radio.device.value == DeviceState.NoDevice) Radio.connect()
    }
}
