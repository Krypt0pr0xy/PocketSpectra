// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.countOf
import app.pocketspectra.data.formatMhz
import app.pocketspectra.i18n.N
import app.pocketspectra.i18n.tr
import app.pocketspectra.i18n.trCount

/**
 * A range of the user's own for the DMR/dPMR/M17/D-STAR/YSF channel search: channels from [from]
 * every [raster] Hz up to [to] (included when it lies on the raster). The start sets the grid, so
 * a raster with an offset (446.10625 MHz in 12.5 kHz steps) is entered as its first channel.
 */
data class VoiceRange(val from: Long, val to: Long, val raster: Int) {
    /** For the preferences: "from,to,raster". */
    fun encode() = "$from,$to,$raster"

    companion object {
        /** The rasters offered (dPMR 6.25, DMR/M17/D-STAR/YSF 12.5, wide 25 kHz). */
        val RASTERS = listOf(6_250, 12_500, 25_000)
        /** Lowest frequency: the same as the frequency keypad of the screen (the tuner's range; no direct sampling here). */
        const val MIN_HZ = 24_000_000L
        const val MAX_HZ = MAX_FREQ_HZ
        /**
         * Longest estimated pass without hits ([passMs]) a range may take, in ms. The pass time
         * follows the width of the range (stick windows), not the number of channels in it. 35 s
         * keeps every range the earlier limit of 2000 channels allowed searchable on both
         * connections (50 MHz in 25 kHz steps: 54 windows, 32.4 s over rtl_tcp).
         */
        const val MAX_PASS_MS = 35_000L
        /** Estimated time per stick window: retune, then two fresh spectra at 25 per second (rtl_tcp: buffered samples are skipped first). */
        const val WINDOW_MS = 150L
        const val WINDOW_NET_MS = 600L

        /**
         * Reads what [encode] wrote; null if it is not a usable range. Checked as over USB (the
         * faster connection): a range stored there stays stored over rtl_tcp, where the screen
         * says why it is too wide.
         */
        fun decode(s: String?): VoiceRange? {
            val p = s?.split(',')?.mapNotNull { it.trim().toLongOrNull() } ?: return null
            if (p.size != 3) return null
            return VoiceRange(p[0], p[1], p[2].toInt()).takeIf { check(it.from, it.to, it.raster) == null }
        }

        /** The default for [mode] before the user has entered one: 1 MHz from [freq] upwards in the mode's raster. */
        fun default(mode: VoiceMode, freq: Long): VoiceRange {
            val from = freq.coerceIn(MIN_HZ, MAX_HZ - 1_000_000)
            return VoiceRange(from, from + 1_000_000, mode.raster)
        }

        /** Number of channels from [from] to [to] in [raster]. */
        fun count(from: Long, to: Long, raster: Int): Long = if (to < from || raster <= 0) 0 else (to - from) / raster + 1

        /** The channel frequencies of the range. */
        fun channels(from: Long, to: Long, raster: Int): List<Long> =
            if (raster <= 0 || to < from) emptyList() else (0 until count(from, to, raster)).map { from + it * raster }

        /**
         * Why the range cannot be searched (one sentence for the screen), null if it can; [network]:
         * over rtl_tcp (slower windows, see [passProblem]).
         */
        fun check(from: Long?, to: Long?, raster: Int, network: Boolean = false): String? = when {
            from == null || to == null -> tr("In MHz eingeben, z. B. 430,000.")
            from < MIN_HZ || to > MAX_HZ ->
                tr("Stick-Bereich: {0} bis {1}.", formatMhz(MIN_HZ, 0).removeSuffix(" MHz"), formatMhz(MAX_HZ, 0))
            from >= to -> tr("Ende muss über dem Anfang liegen.")
            raster !in RASTERS -> tr("Raster wählen.")
            else -> passProblem(VoiceRange(from, to, raster), network)
        }

        /**
         * Why one pass over [r] without hits is too long on this connection ([network]: rtl_tcp),
         * null if it takes at most [MAX_PASS_MS].
         */
        fun passProblem(r: VoiceRange, network: Boolean): String? {
            val ms = passMs(r, network)
            if (ms <= MAX_PASS_MS) return null
            return tr("Ein Durchlauf ohne Funde dauert ca. {0} s, höchstens {1} s: Bereich kleiner.", seconds(ms), MAX_PASS_MS / 1000)
        }

        /**
         * Stick windows one pass over the range needs (as the search groups the channels). Counted
         * on the raster without building the channels: cheap for any range the fields accept.
         */
        fun windows(r: VoiceRange): Int =
            countScanWindows(count(r.from, r.to, r.raster).toInt(), { r.from + it.toLong() * r.raster }, NativeSdr.RATE_ANALOG)

        /** Rough time of one pass in which no channel is busy, in ms. */
        fun passMs(r: VoiceRange, network: Boolean): Long = windows(r) * if (network) WINDOW_NET_MS else WINDOW_MS

        /** [ms] in seconds with one decimal, as the screen shows them ("0,3"). */
        private fun seconds(ms: Long) = String.format(app.pocketspectra.i18n.I18n.locale, "%.1f", ms / 1000.0)

        /** "121 Kanäle · 2 Stick-Fenster · Durchlauf ohne Funde ca. 0,3 s" */
        fun summary(r: VoiceRange, network: Boolean): String {
            val n = count(r.from, r.to, r.raster).toInt()
            val w = windows(r)
            val s = seconds(w * if (network) WINDOW_NET_MS else WINDOW_MS)
            return trCount(w, N("{0} · {1} Stick-Fenster · Durchlauf ohne Funde ca. {2} s||Einzahl"), N("{0} · {1} Stick-Fenster · Durchlauf ohne Funde ca. {2} s"), countOf(n, tr("Kanal"), tr("Kanäle")), w, s)
        }
    }
}
