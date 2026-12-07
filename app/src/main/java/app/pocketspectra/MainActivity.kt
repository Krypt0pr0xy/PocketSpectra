// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Entry point and frame of the UI: the activity, the six main areas (tabs), the navigation for
 * phone / phone landscape / tablet, the device hint and the settings sheet. The screens of the
 * individual areas live in ui/.
 */
package app.pocketspectra

import app.pocketspectra.i18n.tr

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Build
import androidx.compose.material.icons.filled.Flight
import androidx.compose.material.icons.filled.Radio
import androidx.compose.material.icons.filled.Sensors
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Sms
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.ui.AccentDim
import app.pocketspectra.ui.AdsbScreen
import app.pocketspectra.ui.Bg
import app.pocketspectra.ui.Bad
import app.pocketspectra.ui.DabScreen
import app.pocketspectra.ui.DeviceHint
import app.pocketspectra.ui.DigitalScreen
import app.pocketspectra.ui.Good
import app.pocketspectra.ui.IsmScreen
import app.pocketspectra.ui.PocketSpectraTheme
import app.pocketspectra.ui.RadioProScreen
import app.pocketspectra.ui.RadioScreen
import app.pocketspectra.ui.ReportButton
import app.pocketspectra.ui.SettingsSheet
import app.pocketspectra.ui.Surface1
import app.pocketspectra.ui.TextDim
import app.pocketspectra.ui.TextMain
import app.pocketspectra.ui.Warn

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

/** One main area: title, icon and the functions that count as "running in this tab" (for the dot). */
private data class Tab(val title: String, val icon: androidx.compose.ui.graphics.vector.ImageVector, val fns: Set<Function>)

private val TABS get() = listOf(
    Tab(tr("Voice"), Icons.Default.Tune, setOf(Function.RADIO, Function.DIGIVOICE)),
    Tab("DAB+", Icons.Default.Radio, setOf(Function.DAB)),
    Tab("ADS-B", Icons.Default.Flight, setOf(Function.ADSB)),
    Tab("433 MHz", Icons.Default.Sensors, setOf(Function.ISM)),
    Tab(tr("Digital"), Icons.Default.Sms, setOf(Function.PAGER, Function.SSTV, Function.FAX, Function.RTTY, Function.WXSAT, Function.LRPT, Function.AIS, Function.ACARS, Function.APRS, Function.SONDE, Function.VDL2, Function.FT8, Function.DCF77, Function.TETRA, Function.TETRAPOL, Function.P25)),
    Tab(tr("Extras"), Icons.Default.Build, emptySet()),
)
/** Index of the Extras tab, which works without a stick. */
private const val TAB_EXTRAS = 5

/** Screen classes: the layout adapts to the window, from a small phone up to a tablet in landscape. */
internal enum class Layout { PHONE, PHONE_LANDSCAPE, TABLET }

/**
 * Root composable: picks the navigation for the window size (bottom bar, compact side rail or
 * labelled navigation rail), shows onboarding on first start and the settings sheet.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun App() {
    var tab by rememberSaveable { mutableIntStateOf(Radio.prefs.lastTab.coerceIn(0, TABS.lastIndex)) }
    var showSettings by rememberSaveable { mutableStateOf(false) }
    var intro by rememberSaveable { mutableStateOf(!Radio.prefs.onboardingDone) }
    var lastExit by remember { mutableStateOf(Diagnostics.unseenAbnormalExit()) }
    val device by Radio.device.collectAsState()
    val fn by Radio.function.collectAsState()
    val selectTab: (Int) -> Unit = { tab = it; Radio.prefs.lastTab = it }

    val cfg = androidx.compose.ui.platform.LocalConfiguration.current
    val layout = when {
        cfg.screenWidthDp >= 600 && cfg.screenHeightDp >= 480 -> Layout.TABLET
        cfg.screenWidthDp > cfg.screenHeightDp -> Layout.PHONE_LANDSCAPE
        else -> Layout.PHONE
    }
    // wide windows (phone or tablet held sideways) get the large spectrum view in the radio
    val wide = cfg.screenWidthDp > cfg.screenHeightDp && cfg.screenWidthDp >= 600

    val snr by Radio.snr.collectAsState()
    when (layout) {
        Layout.PHONE -> Scaffold(
            containerColor = Bg,
            topBar = {
                TopAppBar(
                    title = { AppTitle() },
                    actions = {
                        DeviceChip(device, compact = snr != null && device is DeviceState.Connected)
                        IconButton(onClick = { showSettings = true }) { Icon(Icons.Default.Settings, tr("Einstellungen")) }
                    },
                    colors = TopAppBarDefaults.topAppBarColors(containerColor = Bg),
                )
            },
            bottomBar = { BottomBar(tab, fn, selectTab) },
        ) { pad ->
            Column(Modifier.fillMaxSize().padding(pad)) {
                AppContent(tab, wide, lastExit, onTab = selectTab, onSettings = { showSettings = true }) { lastExit = null }
            }
        }
        else -> Row(Modifier.fillMaxSize().background(Bg).windowInsetsPadding(WindowInsets.safeDrawing)) {
            val labels = layout == Layout.TABLET
            if (labels) {
                androidx.compose.material3.NavigationRail(
                    containerColor = Surface1,
                    header = {
                        IconButton(onClick = { showSettings = true }) { Icon(Icons.Default.Settings, tr("Einstellungen")) }
                    },
                ) {
                    Spacer(Modifier.weight(1f))
                    TABS.forEachIndexed { i, t ->
                        androidx.compose.material3.NavigationRailItem(
                            selected = tab == i,
                            onClick = { selectTab(i) },
                            icon = { TabIcon(t, fn) },
                            label = { Text(t.title, maxLines = 1, fontSize = 12.sp) },
                        )
                    }
                    Spacer(Modifier.weight(1f))
                }
            } else {
                CompactRail(tab, fn, device is DeviceState.Connected, onSettings = { showSettings = true }, onSelect = selectTab)
            }
            Column(Modifier.weight(1f).fillMaxHeight()) {
                if (labels) {
                    // tablets have room for the title bar as well
                    TopAppBar(
                        title = { AppTitle() },
                        actions = { DeviceChip(device) },
                        colors = TopAppBarDefaults.topAppBarColors(containerColor = Bg),
                        windowInsets = WindowInsets(0),
                    )
                }
                AppContent(tab, wide, lastExit, onTab = selectTab, onSettings = { showSettings = true }) { lastExit = null }
            }
        }
    }
    if (showSettings) SettingsSheet(onIntro = { showSettings = false; intro = true }) { showSettings = false }
    if (intro) app.pocketspectra.ui.OnboardingDialog { intro = false; Radio.prefs.onboardingDone = true }
    else app.pocketspectra.ui.UpdateCheck(auto = true)
}

/** App name plus the SNR of the running function; on a narrow bar the name gives way first. */
@Composable
private fun AppTitle() {
    val snr by Radio.snr.collectAsState()
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(
            "Pocket Spectra", fontWeight = FontWeight.Bold, maxLines = 1,
            overflow = androidx.compose.ui.text.style.TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f, fill = false),
        )
        snr?.let { app.pocketspectra.ui.SnrBadge(it, Modifier.padding(start = 8.dp)) }
    }
}

/** Tab icon with a small green dot when the tab's function is receiving. */
@Composable
private fun TabIcon(t: Tab, fn: Function) {
    Box {
        Icon(t.icon, t.title)
        if (fn in t.fns) Box(Modifier.size(8.dp).clip(CircleShape).background(Good).align(Alignment.TopEnd))
    }
}

/** Narrow side bar for phones held sideways: six tabs must fit into ~360 dp of height. */
@Composable
private fun CompactRail(tab: Int, fn: Function, connected: Boolean, onSettings: () -> Unit, onSelect: (Int) -> Unit) {
    Surface(color = Surface1, modifier = Modifier.fillMaxHeight()) {
        Column(
            Modifier.width(64.dp).fillMaxHeight().verticalScroll(rememberScrollState()).padding(vertical = 4.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(2.dp, Alignment.CenterVertically),
        ) {
            Box {
                IconButton(onClick = onSettings) { Icon(Icons.Default.Settings, tr("Einstellungen")) }
                Box(
                    Modifier.padding(6.dp).size(8.dp).clip(CircleShape).align(Alignment.TopEnd)
                        .background(if (connected) Good else Bad),
                )
            }
            Radio.snr.collectAsState().value?.let { app.pocketspectra.ui.SnrBadgeCompact(it) }
            TABS.forEachIndexed { i, t ->
                val sel = tab == i
                Box(
                    Modifier.size(width = 52.dp, height = 44.dp).clip(RoundedCornerShape(14.dp))
                        .background(if (sel) AccentDim else Color.Transparent)
                        .clickable(role = androidx.compose.ui.semantics.Role.Tab) { onSelect(i) },
                    contentAlignment = Alignment.Center,
                ) {
                    CompositionLocalProvider(LocalContentColor provides if (sel) TextMain else TextDim) { TabIcon(t, fn) }
                }
            }
        }
    }
}

/**
 * Bottom navigation for narrow screens. Own implementation instead of NavigationBar: with six
 * tabs the Material item (64 dp indicator) is wider than the space per tab on small phones,
 * which squeezed the icons and pushed labels off-centre.
 */
@Composable
private fun BottomBar(tab: Int, fn: Function, onSelect: (Int) -> Unit) {
    Surface(color = Surface1) {
        Row(
            Modifier.fillMaxWidth().windowInsetsPadding(WindowInsets.navigationBars).height(68.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            TABS.forEachIndexed { i, t ->
                val sel = tab == i
                Column(
                    Modifier.weight(1f).fillMaxHeight()
                        .clickable(
                            interactionSource = remember { androidx.compose.foundation.interaction.MutableInteractionSource() },
                            indication = androidx.compose.material3.ripple(bounded = false, radius = 32.dp),
                            role = androidx.compose.ui.semantics.Role.Tab,
                        ) { onSelect(i) },
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center,
                ) {
                    Box(
                        Modifier.widthIn(min = 40.dp, max = 56.dp).fillMaxWidth(0.85f).height(30.dp).clip(RoundedCornerShape(15.dp))
                            .background(if (sel) AccentDim else Color.Transparent),
                        contentAlignment = Alignment.Center,
                    ) {
                        CompositionLocalProvider(LocalContentColor provides if (sel) TextMain else TextDim) { TabIcon(t, fn) }
                    }
                    app.pocketspectra.ui.FitText(
                        t.title,
                        Modifier.fillMaxWidth().padding(top = 3.dp, start = 2.dp, end = 2.dp),
                        maxSize = 12.sp,
                        color = if (sel) TextMain else TextDim,
                        fontWeight = if (sel) FontWeight.SemiBold else FontWeight.Normal,
                    )
                }
            }
        }
    }
}

/** Content of the selected tab with the crash hint and the stick connection hint on top. */
@Composable
private fun androidx.compose.foundation.layout.ColumnScope.AppContent(tab: Int, wide: Boolean, lastExit: String?, onTab: (Int) -> Unit, onSettings: () -> Unit, onExitSeen: () -> Unit) {
    val device by Radio.device.collectAsState()
    if (lastExit != null) {
        Surface(color = Surface1, shape = RoundedCornerShape(16.dp), modifier = Modifier.fillMaxWidth().padding(16.dp)) {
            Column(Modifier.padding(16.dp)) {
                Text(tr("{0} Der Fehlerbericht hilft, die Ursache zu finden.", lastExit), fontSize = 14.sp)
                Row {
                    ReportButton(tr("Bericht teilen")) { onExitSeen() }
                    TextButton(onClick = { Diagnostics.markExitSeen(); onExitSeen() }, modifier = Modifier.padding(top = 8.dp)) {
                        Text(tr("Ausblenden"))
                    }
                }
            }
        }
    }
    // the extras work without a stick: no connection hint there
    val source by Radio.source.collectAsState()
    if (tab != TAB_EXTRAS) when (val d = device) {
        is DeviceState.Connected -> {}
        DeviceState.NoDevice -> if (source.network) DeviceHint(
            if (source.host.isBlank()) tr("Netzwerk-Stick gewählt: Trage in den Einstellungen die Adresse des rtl_tcp-Servers ein.")
            else tr("Nicht mit dem rtl_tcp-Server {0} verbunden.", source.address),
            if (source.host.isBlank()) tr("Einstellungen") else tr("Verbinden"),
        ) { if (source.host.isBlank()) onSettings() else Radio.connect() }
        else NoStickHint(onSettings)
        is DeviceState.Connecting -> DeviceHint(tr("Verbinde mit dem rtl_tcp-Server {0} …", d.target), tr("Abbrechen")) { Radio.stop() }
        DeviceState.WaitingForPermission -> DeviceHint(
            tr("Bitte erlaube den Zugriff auf den USB-Stick im Systemdialog."),
            tr("Zugriff anfragen"),
        ) { Radio.connect() }
        is DeviceState.Error -> DeviceHint(d.message, tr("Erneut verbinden")) { Radio.connect() }
        is DeviceState.Reconnecting -> DeviceHint(
            tr("{0} – verbinde automatisch neu", d.reason) + (if (d.attempt > 0) tr(" (Versuch {0})", d.attempt) else "") + " …",
            tr("Abbrechen"),
        ) { Radio.stop() }
    }
    // playing a recording instead of the stick
    val playback by Radio.playback.collectAsState()
    val progress by Radio.playbackProgress.collectAsState()
    playback?.let { p ->
        DeviceHint(tr("Wiedergabe der Aufnahme „{0}“ ({1} %) statt des Sticks.", p.title, (progress * 100).toInt()), tr("Beenden")) { Radio.stopPlayback() }
    }
    // network stick: warn when the WLAN cannot carry the data rate of the current function
    val link by Radio.netLink.collectAsState()
    link?.takeIf { it.slow && device is DeviceState.Connected }?.let {
        DeviceHint(
            String.format(
                app.pocketspectra.i18n.I18n.locale,
                tr("WLAN zu langsam: %.0f von %.0f Mbit/s kommen an, Ton und Daten setzen aus. Näher an den Router gehen oder den Server per Kabel anschließen."),
                it.mbit, it.neededMbit,
            ),
            tr("Einstellungen"),
        ) { onSettings() }
    }
    // maps and the spectrum use the full width; text screens stay readable on tablets
    val fullWidth = tab == 2 || (tab == 0 && wide)
    Box(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.TopCenter) {
        Box(if (fullWidth) Modifier.fillMaxSize() else Modifier.fillMaxHeight().widthIn(max = 760.dp).fillMaxWidth()) {
            when (tab) {
                0 -> app.pocketspectra.ui.VoiceScreen(wide)
                1 -> DabScreen()
                2 -> AdsbScreen()
                3 -> IsmScreen()
                4 -> DigitalScreen()
                else -> app.pocketspectra.ui.ExtrasScreen(onOpenRadio = { onTab(0) })
            }
        }
    }
}

/** Small status chip in the top bar: stick connected / searching / error. */
@Composable
private fun DeviceChip(d: DeviceState, compact: Boolean = false) {
    val (text, color) = when (d) {
        is DeviceState.Connected -> tr("Stick bereit") to Good
        DeviceState.WaitingForPermission -> tr("Freigabe…") to Warn
        is DeviceState.Reconnecting, is DeviceState.Connecting -> tr("Verbinde…") to Warn
        else -> tr("Kein Stick") to Bad
    }
    Surface(
        color = Surface1, shape = RoundedCornerShape(20.dp), onClick = { Radio.connect() },
        modifier = Modifier.padding(start = 8.dp).semantics { contentDescription = text },
    ) {
        Row(Modifier.padding(horizontal = 10.dp, vertical = 6.dp), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.size(8.dp).clip(CircleShape).background(color))
            // while a function receives, the SNR next to the name needs the room; the dot stays
            if (!compact) Text(" $text", fontSize = 12.sp, color = TextDim)
        }
    }
}

/**
 * No USB stick: searches the WLAN for rtl_tcp servers in the background (again every 30 s while
 * the hint is shown). A found server is one tap away; the last used server connects by itself.
 */
@Composable
private fun NoStickHint(onSettings: () -> Unit) {
    val ctx = androidx.compose.ui.platform.LocalContext.current
    val disc by app.pocketspectra.sdr.NetDiscovery.state.collectAsState()
    LaunchedEffect(Unit) {
        while (true) {
            app.pocketspectra.sdr.NetDiscovery.scan(ctx, Radio.prefs.netPort, minAgeMs = 25_000)
            kotlinx.coroutines.delay(30_000)
        }
    }
    LaunchedEffect(disc.lastScan) {
        val known = disc.servers.firstOrNull { it.host == Radio.prefs.netHost && it.port == Radio.prefs.netPort }
        if (known != null && Radio.device.value == DeviceState.NoDevice && !Radio.source.value.network) {
            app.pocketspectra.AppLog.i("Serversuche: verbinde mit bekanntem Server")
            Radio.setSource(true, known.host, known.port)
        }
    }
    val text = tr("Kein RTL-SDR-Stick gefunden. Stecke den Stick über einen USB-OTG-Adapter an.")
    Surface(color = Surface1, shape = RoundedCornerShape(16.dp), modifier = Modifier.fillMaxWidth().padding(16.dp)) {
        Column(Modifier.padding(16.dp)) {
            Text(text, fontSize = 16.sp)
            when {
                disc.servers.isNotEmpty() -> {
                    Text(tr("rtl_tcp-Server im Netzwerk gefunden:"), fontSize = 14.sp, color = TextDim, modifier = Modifier.padding(top = 10.dp))
                    disc.servers.forEach { s ->
                        androidx.compose.material3.FilledTonalButton(onClick = { Radio.setSource(true, s.host, s.port) }, modifier = Modifier.padding(top = 6.dp)) {
                            Text(tr("Verbinden mit {0} ({1})", s.address, s.tuner))
                        }
                    }
                }
                disc.scanning -> Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(top = 10.dp)) {
                    androidx.compose.material3.CircularProgressIndicator(Modifier.size(16.dp), strokeWidth = 2.dp)
                    Spacer(Modifier.width(8.dp))
                    Text(tr("Suche rtl_tcp-Server im Netzwerk …"), fontSize = 14.sp, color = TextDim)
                }
                disc.lastScan > 0 && !disc.noNetwork -> Text(tr("Kein rtl_tcp-Server im Netzwerk gefunden."), fontSize = 14.sp, color = TextDim, modifier = Modifier.padding(top = 10.dp))
            }
            Row {
                androidx.compose.material3.Button(onClick = {
                    Radio.connect()
                    app.pocketspectra.sdr.NetDiscovery.scan(ctx, Radio.prefs.netPort)
                }, modifier = Modifier.padding(top = 12.dp)) { Text(tr("Erneut suchen")) }
            }
        }
    }
}
