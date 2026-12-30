// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.mesh

import app.pocketspectra.i18n.N
import app.pocketspectra.i18n.tr
import org.json.JSONArray
import org.json.JSONObject

/** Networks the app tells apart. */
enum class MeshNet(val label: String) {
    MESHTASTIC("Meshtastic"), MESHCORE("MeshCore"), LORA_APRS("LoRa-APRS"), LORAWAN("LoRaWAN"), OTHER("LoRa")
}

/** One radio setting of the LoRa receiver (lora.h). */
data class LoraSetting(val hz: Long, val bw: Int, val sf: Int) {
    val usable: Boolean get() = hz > 0 && bw in BANDWIDTHS && sf in 7..12

    companion object {
        val BANDWIDTHS = listOf(62_500, 125_000, 250_000, 500_000)
        /** The receiver takes settings this far from the stick's centre, their bandwidth included (LoraRx::kUsedHalfHz). */
        const val HALF_WINDOW_HZ = 900_000L
    }
}

/**
 * A part of a band the stick receives as a whole, with the networks' usual settings in it: all of
 * them are received at the same time. Meshtastic: frequencies by its own rule ([Meshtastic.freq])
 * for the public channel of every preset; MeshCore: its app's list of suggested settings
 * (api.meshcore.nz, 12/2026); LoRa-APRS: 433.775 MHz, SF12, 125 kHz (LoRa_APRS_iGate).
 */
enum class LoraWindow(private val nameDe: String, val centerHz: Long) {
    EU868(N("868 MHz (Europa)"), 869_200_000),
    EU433(N("433 MHz (Europa)"), 433_250_000),
    US_MESHTASTIC(N("Meshtastic USA (906,875)"), 906_550_000),
    US_MESHCORE(N("MeshCore USA (910,525)"), 910_200_000),
    CUSTOM(N("Eigene"), 0);

    val title: String get() = tr(nameDe)

    fun settings(custom: LoraSetting): List<LoraSetting> = when (this) {
        EU868 -> publicMeshtastic(Meshtastic.EU_868) + listOf(
            // the two places a 125 kHz channel can have: which one is the name's hash
            LoraSetting(869_462_500, 125_000, 11), LoraSetting(869_462_500, 125_000, 12),
            LoraSetting(869_587_500, 125_000, 11), LoraSetting(869_587_500, 125_000, 12),
            LoraSetting(869_618_000, 62_500, 7), LoraSetting(869_618_000, 62_500, 8), LoraSetting(869_432_000, 62_500, 7),
        )
        EU433 -> publicMeshtastic(Meshtastic.EU_433) + listOf(
            LoraSetting(433_650_000, 62_500, 8), LoraSetting(433_650_000, 250_000, 11), LoraSetting(433_375_000, 62_500, 9),
            LoraSetting(LORA_APRS_HZ, 125_000, 12),
        )
        US_MESHTASTIC -> listOf(LoraSetting(906_875_000, 250_000, 11))
        US_MESHCORE -> listOf(LoraSetting(910_525_000, 62_500, 7))
        CUSTOM -> listOf(custom)
    }.distinct()

    /** Stick centre: for an own setting [OFFSET_HZ] below it, away from the stick's own line in the middle. */
    fun center(custom: LoraSetting): Long = if (this == CUSTOM) custom.hz - OFFSET_HZ else centerHz

    companion object {
        const val OFFSET_HZ = 350_000L
        const val LORA_APRS_HZ = 433_775_000L

        private fun publicMeshtastic(region: Meshtastic.Region) =
            Meshtastic.Preset.entries.mapNotNull { p -> Meshtastic.freq(region, p.bw, p.title)?.let { LoraSetting(it, p.bw, p.sf) } }
    }
}

/** What the user set: the window, an own radio setting and the channels with their keys. */
data class LoraConfig(
    val window: LoraWindow = LoraWindow.EU868,
    val custom: LoraSetting = LoraSetting(869_525_000, 250_000, 11),
    val channels: List<MeshChannel> = emptyList(),
) {
    val centerHz: Long get() = window.center(custom)

    /** The window's settings and those of the channels, as far as the stick receives them from here. */
    fun plan(): List<LoraSetting> =
        (window.settings(custom) + channels.mapNotNull { it.radio }).distinct().filter(::covers)

    fun covers(s: LoraSetting): Boolean =
        s.usable && kotlin.math.abs(s.hz - centerHz) + s.bw / 2 <= LoraSetting.HALF_WINDOW_HZ

    fun toJson(): String = JSONObject()
        .put("window", window.name).put("hz", custom.hz).put("bw", custom.bw).put("sf", custom.sf)
        .put("channels", JSONArray().apply {
            channels.forEach { c ->
                val o = JSONObject().put("net", c.net.name).put("name", c.name).put("key", c.key.hex())
                c.radio?.let { o.put("hz", it.hz).put("bw", it.bw).put("sf", it.sf) }
                put(o)
            }
        }).toString()

    companion object {
        fun fromJson(json: String): LoraConfig {
            val d = LoraConfig()
            val o = JSONObject(json)
            fun setting(j: JSONObject) = LoraSetting(j.optLong("hz"), j.optInt("bw"), j.optInt("sf")).takeIf { it.usable }
            val a = o.optJSONArray("channels") ?: JSONArray()
            return LoraConfig(
                LoraWindow.entries.firstOrNull { it.name == o.optString("window") } ?: d.window,
                setting(o) ?: d.custom,
                (0 until a.length()).mapNotNull { i ->
                    runCatching {
                        val c = a.getJSONObject(i)
                        MeshChannel(MeshNet.valueOf(c.getString("net")), c.getString("name"), Bytes(c.getString("key").unhex()!!), setting(c))
                    }.getOrNull()
                },
            )
        }
    }
}

/** Bytes with the equality of their content; printed as their number only: a key must not get into a log. */
class Bytes(val b: ByteArray) {
    override fun equals(other: Any?) = other is Bytes && b.contentEquals(other.b)
    override fun hashCode() = b.contentHashCode()
    override fun toString() = "${b.size} Bytes"
    fun hex() = b.hex()
}

/**
 * A channel the user knows the key of. Meshtastic: [key] as the network means it (0, 1, 16 or 32
 * bytes, see [Meshtastic.key]), an empty [name] is the preset's; MeshCore: 16 or 32 bytes.
 * [radio]: where it is received when the channel's link says so.
 */
data class MeshChannel(val net: MeshNet, val name: String, val key: Bytes, val radio: LoraSetting? = null)

fun ByteArray.hex(): String = joinToString("") { "%02x".format(java.util.Locale.ROOT, it.toInt() and 0xFF) }

/** null when it is no hex text of whole bytes. */
fun String.unhex(): ByteArray? {
    if (length % 2 != 0 || any { it !in '0'..'9' && it !in 'a'..'f' && it !in 'A'..'F' }) return null
    return ByteArray(length / 2) { substring(2 * it, 2 * it + 2).toInt(16).toByte() }
}

internal fun ByteArray.u8(i: Int): Int = this[i].toInt() and 0xFF
internal fun ByteArray.le16(i: Int): Int = u8(i) or (u8(i + 1) shl 8)
internal fun ByteArray.le32(i: Int): Long = le16(i).toLong() or (le16(i + 2).toLong() shl 16)

/** Text as sent, or null when the bytes are no UTF-8. */
internal fun ByteArray.utf8(): String? = runCatching {
    Charsets.UTF_8.newDecoder().onMalformedInput(java.nio.charset.CodingErrorAction.REPORT)
        .onUnmappableCharacter(java.nio.charset.CodingErrorAction.REPORT).decode(java.nio.ByteBuffer.wrap(this)).toString()
}.getOrNull()
