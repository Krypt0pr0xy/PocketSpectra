// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import app.pocketspectra.i18n.I18n
import app.pocketspectra.i18n.tr
import app.pocketspectra.update.Release
import app.pocketspectra.update.Updater
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

private sealed interface UpState {
    data object Idle : UpState
    data object Checking : UpState
    data object Current : UpState
    data class Found(val r: Release) : UpState
    data class Loading(val p: Float) : UpState
    data class Failed(val msg: String) : UpState
}

/** Entry for "Internetzugriffe" in "Über": host, use, when it is contacted. */
fun updateService(): Triple<String, String, String>? = Triple(
    "raw.githubusercontent.com, github.com",
    tr("Updates dieser Testversion"),
    tr("Nur wenn du in den Einstellungen „Nach Updates suchen“ antippst, und beim Start, solange „Beim Start nach Updates suchen“ eingeschaltet ist. Übertragen wird nur die Anfrage nach der neuesten Version, als Kennung „PocketSpectra-Android“ statt Gerätemodell und Android-Version. Heruntergeladen wird erst nach „Installieren“."),
)

/**
 * Update check of the direct distribution (see [Updater]). [auto]: check at app start (once per
 * process, not on every rotation), only while the user's switch is on; a dialog appears only when a
 * newer version is on the server, and appears again after a rotation until it is answered
 * ([Updater.startOffer]). Otherwise the button and the switch in the settings.
 */
@Composable
fun UpdateCheck(auto: Boolean) {
    val ctx = LocalContext.current
    val scope = rememberCoroutineScope()
    var st by remember { mutableStateOf<UpState>(UpState.Idle) }
    var loadJob by remember { mutableStateOf<Job?>(null) }
    val check: () -> Unit = {
        st = UpState.Checking
        scope.launch {
            st = runCatching { Updater.check(ctx) }.fold(
                { r ->
                    when {
                        r == null -> if (auto) UpState.Idle else UpState.Current
                        auto && r.versionCode == Updater.declined(ctx) -> UpState.Idle
                        else -> UpState.Found(r)
                    }
                },
                { e -> if (auto) UpState.Idle else UpState.Failed(e.message ?: e.toString()) },
            )
        }
    }
    if (auto) {
        // once per process start, outside this screen's lifetime: a rotation cancels nothing
        LaunchedEffect(Unit) { Updater.startCheck(ctx) }
        val offer by Updater.startOffer.flow.collectAsState()
        // the offer, also on the screen recreated by a rotation while it was open
        LaunchedEffect(offer) { offer?.let { if (st is UpState.Idle) st = UpState.Found(it) } }
    } else {
        var atStart by remember { mutableStateOf(Updater.checkAtStart(ctx)) }
        OutlinedButton(onClick = check, enabled = st !is UpState.Checking && st !is UpState.Loading) {
            Text(if (st is UpState.Checking) tr("Suche Update …") else tr("Nach Updates suchen"))
        }
        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.fillMaxWidth()) {
            Text(tr("Beim Start nach Updates suchen"), modifier = Modifier.weight(1f))
            Switch(checked = atStart, onCheckedChange = { atStart = it; Updater.setCheckAtStart(ctx, it) })
        }
    }

    // answered (or done): the offer of the check at start is not shown again
    val close = { if (auto) Updater.startOffer.answered(); st = UpState.Idle }
    when (val s = st) {
        is UpState.Found -> AlertDialog(
            // tapping outside counts as "Später"
            onDismissRequest = { Updater.decline(ctx, s.r.versionCode); close() },
            title = { Text(tr("Update verfügbar")) },
            text = {
                val mb = String.format(I18n.locale, "%.1f", s.r.size / 1e6)
                Column(Modifier.verticalScroll(androidx.compose.foundation.rememberScrollState())) {
                    // what is new, in the app's language
                    s.r.notesFor(I18n.lang)?.let { n ->
                        Text(tr("Neu in {0}:", s.r.versionName), fontWeight = androidx.compose.ui.text.font.FontWeight.SemiBold)
                        Text(n, modifier = Modifier.padding(top = 4.dp, bottom = 10.dp))
                    }
                    Text(
                        tr("Version {0} ({1}) liegt auf GitHub, {2} MB. „Installieren“ lädt sie herunter und prüft, ob sie mit demselben Schlüssel signiert ist wie diese App; danach fragt Android.", s.r.versionName, s.r.commit, mb),
                        color = TextDim, fontSize = Type.Caption,
                    )
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    st = UpState.Loading(0f)
                    loadJob = scope.launch {
                        runCatching { Updater.download(ctx, s.r) { p -> st = UpState.Loading(p) } }
                            .onSuccess { f -> close(); runCatching { Updater.install(ctx, f) }.onFailure { e -> st = UpState.Failed(e.message ?: e.toString()) } }
                            .onFailure { e -> if (isActive && e !is CancellationException) st = UpState.Failed(e.message ?: e.toString()) }
                    }
                }) { Text(tr("Installieren")) }
            },
            dismissButton = { TextButton(onClick = { Updater.decline(ctx, s.r.versionCode); close() }) { Text(tr("Später")) } },
        )
        is UpState.Loading -> AlertDialog(
            onDismissRequest = {},
            title = { Text(tr("Update wird geladen")) },
            text = {
                Column {
                    LinearProgressIndicator(progress = { s.p }, modifier = Modifier.fillMaxWidth())
                    Spacer(Modifier.height(8.dp))
                    Text("${(s.p * 100).toInt()} %", color = TextDim)
                }
            },
            confirmButton = {},
            dismissButton = { TextButton(onClick = { loadJob?.cancel(); close() }) { Text(tr("Abbrechen")) } },
        )
        is UpState.Current -> AlertDialog(
            onDismissRequest = close,
            title = { Text(tr("Kein Update")) },
            text = { Text(tr("Die installierte Version ist aktuell.")) },
            confirmButton = { TextButton(onClick = close) { Text("OK") } },
        )
        is UpState.Failed -> AlertDialog(
            onDismissRequest = close,
            title = { Text(tr("Update fehlgeschlagen")) },
            text = { Text(s.msg) },
            confirmButton = { TextButton(onClick = close) { Text("OK") } },
        )
        else -> {}
    }
}
