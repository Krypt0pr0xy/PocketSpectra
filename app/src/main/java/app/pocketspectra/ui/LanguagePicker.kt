// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import app.pocketspectra.i18n.I18n
import app.pocketspectra.sdr.Radio

/** Language chips, each in its own language. A tap switches the whole app at once and is stored. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun LanguagePicker(modifier: Modifier = Modifier) {
    val ctx = LocalContext.current
    val current = I18n.lang
    FlowRow(modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        I18n.LANGUAGES.forEach { l ->
            FilterChip(
                selected = l.code == current,
                onClick = {
                    Radio.prefs.language = l.code
                    I18n.load(ctx.applicationContext, l.code)
                },
                label = { Text(l.name, maxLines = 1, softWrap = false) },
            )
        }
    }
}

/** Theme choice: style (Standard, Kontrast, Feuilleton, Magazin, Terminal) and brightness. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ThemePicker(modifier: Modifier = Modifier) {
    Column(modifier.fillMaxWidth()) {
        FlowRow(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            ThemeStyle.entries.forEach { s ->
                FilterChip(
                    selected = AppTheme.style == s,
                    onClick = { AppTheme.set(Radio.prefs, style = s) },
                    label = { Text(s.title, maxLines = 1, softWrap = false) },
                )
            }
        }
        FlowRow(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            ThemeMode.entries.forEach { m ->
                FilterChip(
                    selected = AppTheme.mode == m,
                    onClick = { AppTheme.set(Radio.prefs, mode = m) },
                    label = { Text(m.title, maxLines = 1, softWrap = false) },
                )
            }
        }
    }
}
