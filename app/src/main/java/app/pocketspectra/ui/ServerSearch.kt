// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import app.pocketspectra.i18n.tr
import app.pocketspectra.sdr.FoundServer
import app.pocketspectra.sdr.NetDiscovery

/**
 * "Server im Netzwerk suchen" with what it does, its progress and a cancel; the servers found
 * are listed and only a tap on one of them ([onPick]) uses it, and only while it is still in the
 * phone's own private network. Settings and the no-stick hint.
 */
@Composable
fun ServerSearch(port: Int, onPick: (FoundServer) -> Unit) {
    val ctx = LocalContext.current
    val disc by NetDiscovery.state.collectAsState()
    Column {
        Text(tr("Die Suche fragt die Adressen dieses Netzwerks (WLAN oder LAN) nach einem rtl_tcp-Server ab."), color = TextDim, fontSize = Type.Caption)
        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(top = 4.dp)) {
            if (disc.scanning) {
                CircularProgressIndicator(
                    progress = { if (disc.total > 0) disc.done.toFloat() / disc.total else 0f },
                    modifier = Modifier.size(18.dp), strokeWidth = 2.dp,
                )
                Spacer(Modifier.width(8.dp))
                Text(tr("Suche … {0} von {1}", disc.done, disc.total), color = TextDim, fontSize = Type.Label, modifier = Modifier.weight(1f))
                TextButton(onClick = { NetDiscovery.cancel() }) { Text(tr("Abbrechen")) }
            } else {
                OutlinedButton(onClick = { NetDiscovery.scan(ctx, port) }) { Text(tr("Server im Netzwerk suchen")) }
            }
        }
        disc.servers.forEach { s ->
            FilledTonalButton(onClick = { if (NetDiscovery.mayConnect(ctx, s)) onPick(s) }, modifier = Modifier.padding(top = 4.dp)) {
                Text(tr("Verbinden mit {0} ({1})", s.address, s.name ?: s.tuner))
            }
        }
        when {
            disc.scanning || disc.servers.isNotEmpty() -> {}
            disc.noNetwork -> Text(tr("Kein WLAN oder LAN verbunden."), color = TextDim, fontSize = Type.Caption)
            disc.notPrivate -> Text(tr("Dieses Netz hat keine privaten Adressen: Hier wird nicht gesucht."), color = TextDim, fontSize = Type.Caption)
            disc.lastScan > 0 -> Text(tr("Kein rtl_tcp-Server im Netzwerk gefunden."), color = TextDim, fontSize = Type.Caption)
        }
    }
}
