// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.mesh

import app.pocketspectra.i18n.I18n
import app.pocketspectra.i18n.tr
import java.util.Locale
import javax.crypto.Cipher
import javax.crypto.spec.IvParameterSpec
import javax.crypto.spec.SecretKeySpec

/**
 * Meshtastic's packets: header, encryption (AES-CTR with the channel's key), protobuf content. Read
 * from the firmware (src/mesh: RadioInterface, Channels, CryptoEngine) and its protobuf files; own
 * code. Direct messages between newer devices use the receiver's public key and stay unreadable.
 */
object Meshtastic {
    /** Radio presets with the name an unnamed channel gets from them. */
    enum class Preset(val title: String, val code: Int, val bw: Int, val sf: Int) {
        LONG_FAST("LongFast", 0, 250_000, 11), LONG_SLOW("LongSlow", 1, 125_000, 12),
        MEDIUM_SLOW("MediumSlow", 3, 250_000, 10), MEDIUM_FAST("MediumFast", 4, 250_000, 9),
        SHORT_SLOW("ShortSlow", 5, 250_000, 8), SHORT_FAST("ShortFast", 6, 250_000, 7),
        LONG_MODERATE("LongMod", 7, 125_000, 11), SHORT_TURBO("ShortTurbo", 8, 500_000, 7),
        LONG_TURBO("LongTurbo", 9, 500_000, 11);

        companion object {
            fun of(s: LoraSetting): Preset? = entries.firstOrNull { it.bw == s.bw && it.sf == s.sf }
        }
    }

    /** Band limits in kHz of a region ([code]: its number in a channel link). */
    class Region(val code: Int, val startKHz: Int, val endKHz: Int)

    val EU_433 = Region(2, 433_000, 434_000)
    val EU_868 = Region(3, 869_400, 869_650)
    private val REGIONS = listOf(
        Region(1, 902_000, 928_000), EU_433, EU_868, Region(4, 470_000, 510_000), Region(5, 920_500, 923_500),
        Region(6, 915_000, 928_000), Region(7, 920_000, 923_000), Region(8, 920_000, 925_000), Region(9, 868_700, 869_200),
        Region(10, 865_000, 867_000), Region(11, 864_000, 868_000), Region(12, 920_000, 925_000), Region(14, 433_000, 434_700),
        Region(15, 868_000, 868_600), Region(16, 433_000, 435_000), Region(17, 919_000, 924_000), Region(18, 917_000, 925_000),
        Region(19, 433_000, 434_700), Region(20, 868_000, 869_400), Region(21, 915_000, 918_000), Region(22, 433_050, 434_790),
        Region(23, 433_075, 434_775), Region(24, 863_000, 868_000), Region(25, 865_000, 868_000), Region(26, 902_000, 907_500),
    )

    private val DEFAULT_KEY = "d4f1bb3a20290759f0bcffabcf4e6901".unhex()!!
    const val BROADCAST = 0xFFFFFFFFL
    private const val HEADER = 16

    private fun djb2(s: String): Long = s.toByteArray().fold(5381L) { h, c -> (h * 33 + (c.toInt() and 0xFF)) and 0xFFFFFFFFL }

    /**
     * Frequency of the channel [name] (the first one of a device) at [bw]: the band is cut into
     * channels of the bandwidth, the name's hash or [slot] (from 1) picks one. null: does not fit.
     */
    fun freq(region: Region, bw: Int, name: String, slot: Int = 0): Long? {
        val n = (region.endKHz - region.startKHz) * 1000L / bw
        if (n <= 0) return null
        val k = (if (slot > 0) slot - 1L else djb2(name)) % n
        return region.startKHz * 1000L + bw / 2 + k * bw
    }

    /** The AES key a channel's key setting means: none, one byte (a variant of the public key) or the key, filled up with zeros. */
    fun key(psk: ByteArray): ByteArray = when {
        psk.isEmpty() || (psk.size == 1 && psk[0] == 0.toByte()) -> ByteArray(0)
        psk.size == 1 -> DEFAULT_KEY.copyOf().also { it[15] = (it[15] + psk[0] - 1).toByte() }
        psk.size <= 16 -> psk.copyOf(16)
        else -> psk.copyOf(32)
    }

    fun channelHash(name: String, key: ByteArray): Int = (name.toByteArray() + key).fold(0) { h, b -> h xor (b.toInt() and 0xFF) }

    /** AES-CTR; the counter block starts with packet number and sender. The same both ways. */
    fun crypt(key: ByteArray, id: Long, from: Long, d: ByteArray): ByteArray {
        if (key.isEmpty()) return d
        val iv = ByteArray(16)
        for (i in 0 until 4) { iv[i] = (id shr (8 * i)).toByte(); iv[8 + i] = (from shr (8 * i)).toByte() }
        return Cipher.getInstance("AES/CTR/NoPadding").run {
            init(Cipher.DECRYPT_MODE, SecretKeySpec(key, "AES"), IvParameterSpec(iv))
            doFinal(d)
        }
    }

    fun idText(id: Long): String = String.format(Locale.ROOT, "!%08x", id)

    /** null when it cannot be one of its packets (shorter than the header). */
    fun decode(d: ByteArray, set: LoraSetting, channels: List<MeshChannel>): MeshDecoded? {
        if (d.size < HEADER) return null
        val to = d.le32(0)
        val from = d.le32(4)
        val id = d.le32(8)
        val flags = d.u8(12)
        val hash = d.u8(13)
        val start = flags shr 5
        val limit = flags and 7
        val head = MeshDecoded(
            MeshNet.MESHTASTIC, MeshKind.ENCRYPTED, "m$from/$id",
            from = idText(from), to = if (to == BROADCAST) null else idText(to),
            hops = (start - limit).takeIf { start > 0 && it >= 0 }, viaInternet = flags and 0x10 != 0,
        )
        val body = d.copyOfRange(HEADER, d.size)
        val presetName = Preset.of(set)?.title ?: "Custom"
        val all = channels.filter { it.net == MeshNet.MESHTASTIC } + MeshChannel(MeshNet.MESHTASTIC, "", Bytes(byteArrayOf(1)))
        for (c in all) {
            val name = c.name.ifEmpty { presetName }
            val key = key(c.key.b)
            if (channelHash(name, key) != hash) continue
            val data = Proto.parse(crypt(key, id, from, body)) ?: continue
            // the hash is one byte: a wrong key passes it once in 256, the content's form tells
            val port = data.int(1) ?: continue
            if (port !in 1..511 || !data.only(1..15) || (data.bytes(2) == null && data.size > 1 && data.varint(3) == null)) continue
            return content(head.copy(channel = name), port, data.bytes(2) ?: ByteArray(0), data)
        }
        return head
    }

    private fun content(h: MeshDecoded, port: Int, p: ByteArray, data: Proto): MeshDecoded {
        fun other(kind: MeshKind = MeshKind.OTHER, text: String? = null) = h.copy(kind = kind, text = text)
        if (data.bool(3) && p.size <= 2) return other(MeshKind.REQUEST)
        return when (port) {
            1, 11 -> p.utf8()?.let { h.copy(kind = MeshKind.TEXT, text = it) } ?: other()
            3 -> Proto.parse(p)?.let { m -> position(h, m) } ?: other()
            4 -> Proto.parse(p)?.let { m ->
                h.copy(
                    kind = MeshKind.NODE, text = m.text(2),
                    node = MeshNodeInfo(name = m.text(2)?.ifBlank { null }, short = m.text(3)?.ifBlank { null }, role = role(m.int(7) ?: 0)),
                )
            } ?: other()
            5, 70 -> other(MeshKind.ROUTING)
            8 -> Proto.parse(p)?.let { m ->
                h.copy(kind = MeshKind.WAYPOINT, text = listOfNotNull(m.text(6), m.text(7), place(m.fixed32(2), m.fixed32(3))?.let { (a, b) -> "%.5f, %.5f".format(Locale.ROOT, a, b) }).joinToString(" · "))
            } ?: other()
            67 -> Proto.parse(p)?.let { m -> telemetry(h, m) } ?: other()
            else -> other(text = tr("Anwendung {0}", port))
        }
    }

    private fun place(lat: Int?, lon: Int?): Pair<Double, Double>? =
        if (lat == null || lon == null || (lat == 0 && lon == 0)) null
        else (lat * 1e-7 to lon * 1e-7).takeIf { it.first in -90.0..90.0 && it.second in -180.0..180.0 }

    private fun position(h: MeshDecoded, m: Proto): MeshDecoded {
        val (lat, lon) = place(m.fixed32(1), m.fixed32(2)) ?: return h.copy(kind = MeshKind.POSITION)
        // sent with fewer bits on purpose: the size of the square it lies in
        val bits = m.int(23) ?: 0
        val rough = if (bits in 1..31) Math.scalb(1.0, 32 - bits) * 1e-7 * 111_320 else 0.0
        val alt = m.int(3)
        return h.copy(
            kind = MeshKind.POSITION,
            text = "%.5f, %.5f".format(Locale.ROOT, lat, lon) + (if (rough > 50) " · " + (if (rough >= 1000) tr("auf {0} km genau", one(rough / 1000)) else tr("auf {0} m genau", Math.round(rough))) else ""),
            node = MeshNodeInfo(lat = lat, lon = lon, altM = alt),
        )
    }

    private fun telemetry(h: MeshDecoded, m: Proto): MeshDecoded {
        val dev = m.message(2)
        val env = m.message(3)
        val battery = dev?.int(1)
        val volt = dev?.float(2)
        val parts = listOfNotNull(
            battery?.let { if (it > 100) tr("Netzbetrieb") else tr("Akku {0} %", it) },
            volt?.takeIf { it > 0 }?.let { "${two(it)} V" },
            dev?.float(3)?.let { tr("Kanal belegt {0} %", one(it.toDouble())) },
            env?.float(1)?.let { "${one(it.toDouble())} °C" },
            env?.float(2)?.let { "${Math.round(it)} %" },
            env?.float(3)?.let { "${Math.round(it)} hPa" },
        )
        return h.copy(
            kind = MeshKind.TELEMETRY, text = parts.joinToString(" · ").ifEmpty { null },
            node = MeshNodeInfo(
                battery = battery, voltage = volt?.takeIf { it > 0 },
                sensors = env?.let { listOfNotNull(it.float(1)?.let { v -> "${one(v.toDouble())} °C" }, it.float(2)?.let { v -> "${Math.round(v)} %" }, it.float(3)?.let { v -> "${Math.round(v)} hPa" }).joinToString(" · ").ifEmpty { null } },
            ),
        )
    }

    private fun one(v: Double) = String.format(I18n.locale, "%.1f", v)
    private fun two(v: Float) = String.format(I18n.locale, "%.2f", v)

    private fun role(r: Int): String? = when (r) {
        0, 1, 8, 12 -> null       // ordinary devices
        2, 3, 11 -> tr("Router")
        4 -> tr("Repeater")
        5, 10 -> tr("Tracker")
        6 -> tr("Sensor")
        7 -> "TAK"
        9 -> tr("Fundsache")
        else -> null
    }

    /**
     * The channels of a channel link (https://meshtastic.org/e/#…, also with ?add=true) with the
     * radio setting they share; null when it is none.
     */
    fun parseLink(link: String): List<MeshChannel>? {
        val s = link.trim()
        if (!s.contains("meshtastic.org/", true) || '#' !in s) return null
        val raw = base64(s.substringAfterLast('#').substringBefore('?')) ?: return null
        val set = Proto.parse(raw) ?: return null
        val list = set.all(1).mapNotNull { Proto.parse(it) }
        if (list.isEmpty()) return null
        val radio = set.message(2)?.let { radio(it, list[0].text(3).orEmpty()) }
        return list.map { MeshChannel(MeshNet.MESHTASTIC, it.text(3).orEmpty(), Bytes(it.bytes(2) ?: ByteArray(0)), radio) }
    }

    private fun radio(l: Proto, primary: String): LoraSetting? {
        val preset = if (l.bool(1)) Preset.entries.firstOrNull { it.code == (l.int(2) ?: 0) } ?: return null else null
        val bw = preset?.bw ?: when (val k = l.int(3) ?: return null) { 62 -> 62_500; else -> k * 1000 }
        val sf = preset?.sf ?: l.int(4) ?: return null
        val hz = l.float(14)?.takeIf { it > 0 }?.let { Math.round(it * 1e6 / 100) * 100 }
            ?: REGIONS.firstOrNull { it.code == (l.int(7) ?: 0) }?.let { freq(it, bw, primary.ifEmpty { preset?.title ?: "Custom" }, l.int(11) ?: 0) }
            ?: return null
        val off = Math.round((l.float(6) ?: 0f) * 1e6)
        return LoraSetting(hz + off, bw, sf).takeIf { it.usable }
    }

    internal fun base64(s: String): ByteArray? = runCatching {
        java.util.Base64.getDecoder().decode(s.trim().trimEnd('=').replace('-', '+').replace('_', '/').let { it + "=".repeat((4 - it.length % 4) % 4) })
    }.getOrNull()

    /**
     * A key as people pass it on: "default" or empty for the public one, "none", base64 as the
     * Meshtastic app shows it, or hex. null when it is no key.
     */
    fun parseKey(s: String): ByteArray? {
        val t = s.trim()
        when (t.lowercase(Locale.ROOT)) {
            "", "default" -> return byteArrayOf(1)
            "none" -> return byteArrayOf(0)
        }
        val b = t.removePrefix("0x").takeIf { it.length in setOf(2, 32, 64) }?.unhex() ?: base64(t) ?: return null
        return b.takeIf { it.size == 1 || it.size == 16 || it.size == 32 }
    }
}
