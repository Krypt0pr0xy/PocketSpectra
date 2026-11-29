// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.i18n.tr

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties

// "Über" dialog: version, purpose, privacy notes and the list of third-party components with licences.

private data class Component(val name: String, val license: String, val use: String)

/** Third-party code shipped in the app (sources in third_party/, see docs/THIRD_PARTY.md). */
private val COMPONENTS get() = listOf(
    Component(tr("librtlsdr (Osmocom)"), "GPL-2.0", tr("Treiber für RTL2832U-Sticks")),
    Component("libusb", "LGPL-2.1", tr("USB-Zugriff")),
    Component(tr("welle.io (mit faad2, mpg123, kiss_fft)"), "GPL-2.0", "DAB+"),
    Component("rtl_433", "GPL-2.0", tr("Funksensoren, Signalanalyse")),
    Component(tr("dump1090-fa (FlightAware)"), "GPL-2.0+", "ADS-B"),
    Component("multimon-ng", "GPL-2.0", "POCSAG, FLEX"),
    Component(tr("meteor_demod, meteor_decode"), "MIT", tr("Meteor-LRPT")),
    Component(tr("Robot36 (xdsopl)"), "0BSD", "SSTV"),
    Component("mbelib", "ISC", tr("Sprachdekodierung DMR/dPMR (AMBE+2)")),
    Component(tr("osmdroid, mapsforge"), tr("Apache-2.0 / LGPL-3.0"), tr("Karten, Offline-Straßenkarten")),
    Component(tr("Coil"), tr("Apache-2.0"), tr("Flugzeugfotos")),
    Component(tr("AndroidX, Jetpack Compose, Kotlin"), tr("Apache-2.0"), tr("Oberfläche")),
)

/** External data and services (shown with their licence/attribution). */
private val DATA get() = listOf(
    tr("Karten © OpenStreetMap-Mitwirkende (ODbL), Kacheln von tile.openstreetmap.org"),
    tr("Offline-Straßenkarten: download.mapsforge.org (© OpenStreetMap-Mitwirkende)"),
    tr("Grundkarte: Natural Earth (gemeinfrei)"),
    tr("Airlines: OpenFlights (ODbL)"),
    tr("Flugzeugtyp, Kennzeichen, Route: adsbdb.com; Fotos: airport-data.com"),
    tr("Satelliten-Bahndaten: CelesTrak"),
)

/** "Über Pocket Spectra": version, licence, components, data sources, privacy. */
@Composable
fun AboutDialog(onDismiss: () -> Unit) {
    val ctx = LocalContext.current
    val lic = rememberLicenses()
    var licenses by remember { mutableStateOf(false) }
    val version = runCatching { ctx.packageManager.getPackageInfo(ctx.packageName, 0).versionName }.getOrNull() ?: ""
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Surface(color = Bg, modifier = Modifier.fillMaxSize()) {
            Box(Modifier.fillMaxSize(), contentAlignment = Alignment.TopCenter) {
                Column(
                    Modifier.fillMaxHeight().widthIn(max = 640.dp).fillMaxWidth().verticalScroll(rememberScrollState()).padding(20.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text("Pocket Spectra", fontSize = Type.Display, fontWeight = FontWeight.Bold)
                            Text(tr("Version {0}", version), color = TextDim, fontSize = Type.Label)
                        }
                        IconButton(onClick = onDismiss) { Icon(Icons.Default.Close, tr("Schließen")) }
                    }
                    Text(
                        tr("Funkempfänger für RTL-SDR-Sticks: Radio, DAB+, Flugzeuge, Funksensoren, Pager, SSTV, Wettersatelliten, Schiffe, ACARS, VDL2, APRS, Wetterballons und DMR/dPMR – am USB-Anschluss oder im Netzwerk. Funktioniert ohne Internet."),
                        fontSize = Type.Body,
                    )
                    SectionTitle(tr("Lizenz"))
                    Text(appLicenseSentence(lic), fontSize = Type.Label, color = TextDim)
                    OutlinedButton(onClick = { licenses = true }) { Text(tr("Lizenzen und Quellcode")) }
                    Text(
                        tr("Eigene Decoder in der App: Radio-DSP mit RDS, automatischer UKW-Bandbreite, Stereo-Überblendung, Rauschunterdrückung, Auto-Feinabstimmung und Stick-Kalibrierung, AIS, ACARS, VDL2, APRS-Auswertung, Radiosonden (RS41), DMR, dPMR, NOAA-APT, rtl_tcp-Anbindung und der Antennenrechner. Als Vorlage für Konstanten und Rahmenaufbau dienten dumpvdl2 und dsd-fme (beide nur gelesen, nicht enthalten)."),
                        fontSize = Type.Label, color = TextDim,
                    )
                    SectionTitle(tr("Enthaltene Software"))
                    COMPONENTS.forEach { c ->
                        Surface(color = Surface1, shape = RoundedCornerShape(Corner.M), modifier = Modifier.fillMaxWidth()) {
                            Row(Modifier.padding(horizontal = 12.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                                Column(Modifier.weight(1f)) {
                                    Text(c.name, fontSize = Type.Body, fontWeight = FontWeight.SemiBold)
                                    Text(c.use, fontSize = Type.Caption, color = TextDim)
                                }
                                Text(c.license, fontSize = Type.Caption, color = Accent, modifier = Modifier.padding(start = 8.dp))
                            }
                        }
                    }
                    SectionTitle(tr("Daten und Dienste"))
                    DATA.forEach { Text("• $it", fontSize = Type.Label, color = TextDim) }
                    SectionTitle(tr("Datenschutz"))
                    Text(
                        tr("Pocket Spectra hat kein Konto, keine Werbung und keine Statistik. Empfangene Daten bleiben auf dem Gerät. Mit Internet werden nur Kartenkacheln, Bahndaten und – abschaltbar – zu einem Flugzeug dessen öffentlicher Transpondercode und Rufzeichen abgefragt. Der Standort für die Satellitenvorhersage bleibt auf dem Gerät."),
                        fontSize = Type.Label, color = TextDim,
                    )
                    SectionTitle(tr("Rechtliches"))
                    Text(
                        tr("Der Empfang von Funk ist in Deutschland erlaubt. Nachrichten, die nicht für dich bestimmt sind (z. B. Pager, Flugfunk, ACARS), darfst du nach § 5 TDDDG weder aufzeichnen noch weitergeben."),
                        fontSize = Type.Label, color = TextDim,
                    )
                    Spacer(Modifier.padding(8.dp))
                }
            }
        }
    }
    if (licenses) LicensesDialog { licenses = false }
}
