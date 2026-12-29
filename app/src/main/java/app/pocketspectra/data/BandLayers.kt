// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import androidx.compose.ui.graphics.Color
import app.pocketspectra.i18n.N
import app.pocketspectra.i18n.tr

/** What a sub-band of the amateur band plan is for; each with its colour in the spectrum. */
enum class SegmentKind(private val labelDe: String, val color: Color) {
    CW(N("CW"), Color(0xFF4F8EF7)),
    NARROW(N("Schmalband · Digimodes"), Color(0xFFB57EDC)),
    AUTO(N("Digimodes · automatische Stationen"), Color(0xFF9C6ADE)),
    SSB(N("Alle Modes · Phonie (SSB)"), Color(0xFF3FBF7F)),
    ALL(N("All Mode inkl. FM"), Color(0xFF7CC56B)),
    FM(N("FM Simplex"), Color(0xFFF2A541)),
    REPEATER(N("Relais · kein Simplex"), Color(0xFF9AA7B4)),
    DATA(N("Daten · keine Sprache"), Color(0xFF8A97A4)),
    OTHER(N("Sonstige Nutzung"), Color(0xFF7A8794)),
    GUARD(N("Schutzband"), Color(0xFF6A7784)),
    BEACON(N("Baken · nicht senden"), Color(0xFFD9C35A)),
    SATELLITE(N("Satellit · kein Erdfunk"), Color(0xFF38C6D9)),
    ;

    val label: String get() = tr(labelDe)
}

/** One sub-band [start, end) of a band plan layer. */
data class PlanSegment(val start: Long, val end: Long, val kind: SegmentKind, val labelDe: String) {
    val label: String get() = tr(labelDe)
}

/** Kinds of marked frequencies (calling, FT8, emergency, channels, ...). */
enum class MarkKind(val color: Color) {
    CALL(Color(0xFF3FBF7F)),
    FT8(Color(0xFFB57EDC)),
    QRP(Color(0xFF4F8EF7)),
    EMERGENCY(Color(0xFFE06C75)),
    BEACON(Color(0xFFD9C35A)),
    INFO(Color(0xFF9AA7B4)),
    CHANNEL(Color(0xFFF2A541)),
    DX(Color(0xFF38C6D9)),
}

/**
 * One marked frequency. [labelDe] is a text to translate; [plain] is shown as it is (a channel
 * number). [short] is what fits beside the line when the marks are close.
 */
data class PlanMark(val hz: Long, val kind: MarkKind, val labelDe: String = "", val plain: String = "", val short: String = "") {
    val label: String get() = plain.ifEmpty { tr(labelDe) }
    val shortLabel: String get() = short.ifEmpty { label }
}

/** The layers that can be shown on the spectrum, each switched on its own. */
enum class BandLayer(private val labelDe: String, private val noteDe: String, val defaultOn: Boolean) {
    AMATEUR_DL(N("Amateurfunk-Bandplan DL"), N("Teilbänder und Anruffrequenzen von 160 m bis 23 cm (IARU Region 1, AFuV). Daten: Bandplan DL von DM6AX (MIT)"), true),
    CB_DL(N("CB-Funk-Kanäle"), N("Kanäle 1–80 nach deutscher Zuteilung (26,565–27,405 MHz)"), true),
    PMR446(N("PMR446-Kanäle"), N("Kanäle 1–16 (446,00625–446,19375 MHz)"), true),
    FREENET(N("Freenet-Kanäle"), N("Kanäle 1–6 (149,025–149,0875 MHz)"), true),
    LPD433(N("LPD-Kanäle (433 MHz)"), N("Kanäle 1–69 (433,075–434,775 MHz)"), false),
    MARINE(N("Seefunk-Kanäle"), N("UKW-Kanäle mit der Frequenz, die man hört (Küstenfunk bei Duplex), AIS"), true),
    DX_SPOTS(N("DX-Spots"), N("Wer gerade wo gehört wird, aus dem DX-Cluster (nur wenn unter Extras → DX-Cluster der Abruf an ist)"), false),
    ;

    val label: String get() = tr(labelDe)
    val note: String get() = tr(noteDe)
    val segments: List<PlanSegment> get() = if (this == AMATEUR_DL) AMATEUR_DL_SEGMENTS else emptyList()
    val marks: List<PlanMark> by lazy {
        when (this) {
            AMATEUR_DL -> AMATEUR_DL_MARKS
            CB_DL -> CB_DL_CHANNELS.mapIndexed { i, hz -> channel(hz, "CB ${i + 1}", "${i + 1}") }
            PMR446 -> (0 until 16).map { channel(446_006_250L + it * 12_500L, "PMR ${it + 1}", "${it + 1}") }
            FREENET -> (0 until 6).map { channel(149_025_000L + it * 12_500L, "Freenet ${it + 1}", "${it + 1}") }
            LPD433 -> (0 until 69).map { channel(433_075_000L + it * 25_000L, "LPD ${it + 1}", "${it + 1}") }
            MARINE -> MARINE_CHANNELS
            DX_SPOTS -> emptyList()  // changing: see layerMarksIn
        }
    }
}

private fun channel(hz: Long, label: String, short: String) = PlanMark(hz, MarkKind.CHANNEL, plain = label, short = short)

/**
 * CB channels 1–80 in Germany: 1–40 the CEPT raster (with the swapped channels 23–25), 41–80
 * the German extension from 26,565 MHz.
 */
internal val CB_DL_CHANNELS: List<Long> = buildList {
    val low = longArrayOf(26_965, 26_975, 26_985, 27_005, 27_015, 27_025, 27_035, 27_055, 27_065, 27_075,
        27_085, 27_105, 27_115, 27_125, 27_135, 27_155, 27_165, 27_175, 27_185, 27_205,
        27_215, 27_225, 27_255, 27_235, 27_245)
    low.forEach { add(it * 1_000) }
    for (i in 26..40) add((27_265L + (i - 26) * 10) * 1_000)
    for (i in 41..80) add((26_565L + (i - 41) * 10) * 1_000)
}

/** Marine VHF channels that a ship and a coast station use alike (simplex). */
private val MARINE_SIMPLEX = setOf(6, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 67, 68, 69, 71, 72, 73, 74, 75, 76, 77, 87, 88)

/**
 * Marine VHF channels at the frequency one hears: simplex channels at the ship frequency, duplex
 * channels at the coast station's (ship + 4.6 MHz); channel 70 is DSC, AIS 1 and 2 at the end.
 */
internal val MARINE_CHANNELS: List<PlanMark> = buildList {
    val channels = (1..28) + (60..88)
    for (ch in channels) {
        val ship = if (ch <= 28) 156_000_000L + ch * 50_000L else 156_025_000L + (ch - 60) * 50_000L
        val simplex = ch in MARINE_SIMPLEX || ch == 70
        val hz = if (simplex) ship else ship + 4_600_000L
        val kind = when (ch) { 16 -> MarkKind.EMERGENCY; 70 -> MarkKind.INFO; else -> MarkKind.CHANNEL }
        add(when (ch) {
            16 -> PlanMark(hz, kind, labelDe = N("K16 Not- und Anruf"), short = "16")
            70 -> PlanMark(hz, kind, labelDe = N("K70 DSC (digitaler Selektivruf)"), short = "70")
            else -> PlanMark(hz, kind, plain = "K$ch", short = "$ch")
        })
    }
    add(PlanMark(161_975_000L, MarkKind.INFO, plain = "AIS 1", short = "AIS"))
    add(PlanMark(162_025_000L, MarkKind.INFO, plain = "AIS 2", short = "AIS"))
}.sortedBy { it.hz }

/** The marks and sub-bands of the switched-on layers between [start] and [end]. */
fun layerMarksIn(layers: Set<BandLayer>, start: Long, end: Long): List<PlanMark> =
    layers.flatMap { l -> (if (l == BandLayer.DX_SPOTS) DxSpots.marks() else l.marks).filter { it.hz in start..end } }.sortedBy { it.hz }

fun layerSegmentsIn(layers: Set<BandLayer>, start: Long, end: Long): List<PlanSegment> =
    layers.flatMap { l -> l.segments.filter { it.end > start && it.start < end } }
