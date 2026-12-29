// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import app.pocketspectra.i18n.tr
import app.pocketspectra.sdr.AutoRecorder

/**
 * A minute before a planned program starts while something is being received: the program would
 * end it. "Überspringen" leaves out this start (a repeating program stays planned), "OK" lets it come.
 */
@Composable
fun AutoRecUpcomingDialog() {
    val u by AutoRecorder.upcoming.collectAsState()
    val up = u ?: return
    val time = java.text.DateFormat.getTimeInstance(java.text.DateFormat.SHORT, app.pocketspectra.i18n.I18n.locale).format(java.util.Date(up.at))
    AlertDialog(
        onDismissRequest = { AutoRecorder.dismissUpcoming() },
        containerColor = Surface1,
        title = { Text(tr("Auto-Recorder startet um {0}", time)) },
        text = { Text(tr("Das Programm „{0}“ beendet dann den laufenden Empfang. Überspringen lässt diesen einen Start aus; ein wiederholtes Programm bleibt geplant.", up.name)) },
        confirmButton = { TextButton(onClick = { AutoRecorder.dismissUpcoming() }) { Text(tr("OK")) } },
        dismissButton = { TextButton(onClick = { AutoRecorder.skip(up.id) }) { Text(tr("Überspringen")) } },
    )
}
