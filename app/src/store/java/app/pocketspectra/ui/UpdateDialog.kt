// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import androidx.compose.runtime.Composable

// Store distribution: no updater. These stand in for src/direct/.../ui/UpdateDialog.kt, so that
// main compiles against the same names in both builds.

/** Nothing to show: stores and F-Droid update the app themselves. */
@Suppress("UNUSED_PARAMETER")
@Composable
fun UpdateCheck(auto: Boolean) {}
