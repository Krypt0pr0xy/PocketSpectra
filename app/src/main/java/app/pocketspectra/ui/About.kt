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
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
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

private data class Service(val host: String, val use: String, val contacted: String)

/** Every internet access of the app: host, purpose, and when it happens and what is sent. */
private val SERVICES get() = listOf(
    Service(
        "tile.openstreetmap.org", tr("Kartenkacheln"),
        tr("Solange eine Karte geöffnet ist und Internet da ist. Übertragen wird der angezeigte Kartenausschnitt. Anderer Server: Einstellungen → Karten."),
    ),
    Service(
        "celestrak.org", tr("Satelliten-Bahndaten"),
        tr("Beim Öffnen von Digital → Satelliten, wenn die gespeicherten Bahndaten älter als 12 Stunden sind, und über „Abgleichen“. Übertragen werden die Katalognummern der sechs Satelliten."),
    ),
    Service(
        "adsbdb.com", tr("Flugzeugtyp, Kennzeichen, Route"),
        tr("Ausgeschaltet, bis du es im Tab ADS-B einschaltest. Dann für jedes empfangene Flugzeug, auch im Hintergrund. Übertragen werden Transpondercode und Rufzeichen."),
    ),
    Service(
        "airport-data.com", tr("Flugzeugfotos"),
        tr("Nur bei eingeschalteter Flugzeugabfrage, wenn du die Details eines Flugzeugs mit Foto öffnest."),
    ),
    Service(
        "download.mapsforge.org", tr("Offline-Straßenkarten"),
        tr("Wenn du die Liste der Offline-Karten öffnest (Dateigrößen) und wenn du eine Karte herunterlädst."),
    ),
    Service(
        "triq.org", tr("Pulsanzeige der Signalanalyse"),
        tr("Nur wenn du „Pulse online“ antippst: der Browser öffnet die Seite, die Pulsdaten stehen in der Adresse."),
    ),
    Service(
        "rtl_tcp", tr("Stick im Netzwerk"),
        tr("Nur der Server, den du in den Einstellungen einträgst."),
    ),
)

/** "Über Pocket Spectra": version, licence, components, data sources, privacy. */
@Composable
fun AboutDialog(onDismiss: () -> Unit) {
    val ctx = LocalContext.current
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
                    Text(
                        tr("Freie Software unter der GNU General Public License, Version 2 oder später (GPL-2.0-or-later). Du darfst die App nutzen, weitergeben und verändern; der Quellcode gehört dazu. Sie wird ohne jede Gewährleistung bereitgestellt."),
                        fontSize = Type.Label, color = TextDim,
                    )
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
                    SectionTitle(tr("Internetzugriffe"))
                    Text(
                        tr("Die App nutzt das Internet nur für das Folgende und nur dann, wenn die genannte Ansicht offen ist oder du es auslöst. Der jeweilige Dienst sieht dabei deine IP-Adresse."),
                        fontSize = Type.Label, color = TextDim,
                    )
                    SERVICES.forEach { s ->
                        Surface(color = Surface1, shape = RoundedCornerShape(Corner.M), modifier = Modifier.fillMaxWidth()) {
                            Column(Modifier.padding(horizontal = 12.dp, vertical = 8.dp)) {
                                Text("${s.host} · ${s.use}", fontSize = Type.Body, fontWeight = FontWeight.SemiBold)
                                Text(s.contacted, fontSize = Type.Caption, color = TextDim)
                            }
                        }
                    }
                    SectionTitle(tr("Datenschutz"))
                    Text(
                        tr("Pocket Spectra hat kein Konto, keine Werbung und keine Statistik. Empfangene Daten bleiben auf dem Gerät. Was die App aus dem Internet abruft und was sie dabei sendet, steht oben unter „Internetzugriffe“; die Flugzeugabfrage ist ausgeschaltet, bis du sie einschaltest. Der Standort für die Satellitenvorhersage bleibt auf dem Gerät."),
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
}
