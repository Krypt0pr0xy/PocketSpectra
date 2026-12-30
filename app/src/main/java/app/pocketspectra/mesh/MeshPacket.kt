// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.mesh

/** One packet as the native receiver gives it (LoraRx::poll). */
class LoraFrame(val set: LoraSetting, val codingRate: Int, val sync: Int, val crcOk: Boolean?, val snrDb: Float, val offsetHz: Float, val data: ByteArray) {
    companion object {
        /** One record, fields separated by 0x1F; null when it is not one. */
        fun parse(r: String): LoraFrame? {
            val f = r.split('\u001f')
            if (f.size < 9) return null
            return LoraFrame(
                LoraSetting(f[0].toLongOrNull() ?: return null, f[1].toIntOrNull() ?: return null, f[2].toIntOrNull() ?: return null),
                f[3].toIntOrNull() ?: return null, f[4].toIntOrNull() ?: return null,
                when (f[5]) { "1" -> true; "0" -> false; else -> null },
                f[6].toFloatOrNull() ?: 0f, f[7].toFloatOrNull() ?: 0f, f[8].unhex() ?: return null,
            )
        }
    }
}

/** What a packet carries. */
enum class MeshKind { TEXT, NODE, POSITION, TELEMETRY, WAYPOINT, ROUTING, REQUEST, ENCRYPTED, OTHER }

/**
 * A packet as a network's rules read it. [dedupe] is the same for the copies repeaters send of one
 * packet. [node]: what it says about its sender.
 */
data class MeshDecoded(
    val net: MeshNet,
    val kind: MeshKind,
    val dedupe: String,
    /** Sender's key in the device list; null when the packet does not name it. */
    val from: String? = null,
    /** Sender as text when only that is known (MeshCore channel messages: a name anyone can choose). */
    val fromName: String? = null,
    val to: String? = null,
    /** Repeaters passed so far. */
    val hops: Int? = null,
    val channel: String? = null,
    val text: String? = null,
    val node: MeshNodeInfo? = null,
    val viaInternet: Boolean = false,
)

/** What one packet tells about a device; null: not said. */
data class MeshNodeInfo(
    val name: String? = null,
    val short: String? = null,
    val role: String? = null,
    val lat: Double? = null,
    val lon: Double? = null,
    val altM: Int? = null,
    val battery: Int? = null,
    val voltage: Float? = null,
    val sensors: String? = null,
    val comment: String? = null,
)

/** Picks the network by the sync word and the content. */
object MeshDecoder {
    const val SYNC_MESHTASTIC = 0x2B
    const val SYNC_PRIVATE = 0x12   // MeshCore, LoRa-APRS and many others
    const val SYNC_LORAWAN = 0x34

    fun decode(f: LoraFrame, channels: List<MeshChannel>): MeshDecoded {
        val d = when (f.sync) {
            SYNC_MESHTASTIC -> Meshtastic.decode(f.data, f.set, channels)
            SYNC_PRIVATE -> LoraAprs.decode(f.data) ?: MeshCore.decode(f.data, channels)
            SYNC_LORAWAN -> MeshDecoded(MeshNet.LORAWAN, MeshKind.ENCRYPTED, "w" + f.data.hex())
            else -> null
        }
        return d ?: MeshDecoded(MeshNet.OTHER, MeshKind.OTHER, "x" + f.data.hex())
    }
}

/** LoRa-APRS: "<", 0xFF, 0x01, then the packet as text (TNC2). */
object LoraAprs {
    /** The packet's text, null when it is none. */
    fun tnc2(d: ByteArray): String? {
        if (d.size < 8 || d.u8(0) != 0x3C || d.u8(1) != 0xFF || d.u8(2) != 0x01) return null
        val s = String(d, 3, d.size - 3, Charsets.ISO_8859_1).trimEnd('\u0000', '\r', '\n')
        return (d.copyOfRange(3, d.size).utf8()?.trimEnd('\u0000', '\r', '\n') ?: s).takeIf { it.indexOf('>') in 1..9 && ':' in it }
    }

    fun decode(d: ByteArray): MeshDecoded? {
        val t = tnc2(d) ?: return null
        val head = t.substringBefore(':')
        val info = t.substringAfter(':')
        val from = head.substringBefore('>')
        // digipeaters passed are marked with *: the last one marked counts with those before it
        val hops = head.split(',').drop(1).let { p -> p.indexOfLast { it.endsWith("*") } + 1 }
        val p = runCatching { app.pocketspectra.sdr.AprsParser.lineOrNull("APRS: $t") }.getOrNull()
        val msg = info.startsWith(":") && info.length > 11 && info[10] == ':'
        return MeshDecoded(
            MeshNet.LORA_APRS,
            when { msg -> MeshKind.TEXT; p?.lat != null -> MeshKind.POSITION; else -> MeshKind.OTHER },
            "a$from$info", from = from, to = if (msg) info.substring(1, 10).trim() else null, hops = hops,
            text = if (msg) info.substring(11).substringBeforeLast('{') else info,
            node = MeshNodeInfo(
                name = from, lat = p?.lat, lon = p?.lon, altM = p?.altitudeM, comment = p?.comment?.ifBlank { null },
            ),
        )
    }
}
