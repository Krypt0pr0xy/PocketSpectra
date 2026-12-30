// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.mesh

import app.pocketspectra.i18n.tr
import java.security.MessageDigest
import java.util.Locale
import javax.crypto.Cipher
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

/**
 * MeshCore's packets (docs/packet_format.md and payloads.md of its firmware; own code): route and
 * path, open adverts of the devices, and channel messages with a shared key (AES-128 ECB, two bytes
 * of an HMAC-SHA256). Direct messages use the devices' own keys and stay unreadable.
 */
object MeshCore {
    /** The key every MeshCore app has for its channel "Public". */
    val PUBLIC = MeshChannel(MeshNet.MESHCORE, "Public", Bytes("8b3387e9c5cdea6ac9e5edbaa115cd72".unhex()!!))

    private const val MAX_PATH = 64
    private const val MAX_PAYLOAD = 184

    private fun sha256(b: ByteArray) = MessageDigest.getInstance("SHA-256").digest(b)

    /** A hashtag channel's key follows from its name ("#test"). */
    fun hashtagKey(name: String): ByteArray = sha256(name.toByteArray()).copyOf(16)

    fun channelHash(key: ByteArray): Int = sha256(key).u8(0)

    /** null when the bytes cannot be a packet of version 1. */
    fun decode(d: ByteArray, channels: List<MeshChannel>): MeshDecoded? {
        if (d.size < 3) return null
        val head = d.u8(0)
        if (head shr 6 != 0) return null
        val route = head and 3
        val type = (head shr 2) and 15
        var p = 1
        if (route == 0 || route == 3) p += 4
        if (p >= d.size) return null
        val count = d.u8(p) and 63
        val size = (d.u8(p) shr 6) + 1
        p++
        if (size == 4 || count * size > MAX_PATH || p + count * size >= d.size) return null
        p += count * size
        val b = d.copyOfRange(p, d.size)
        if (b.size > MAX_PAYLOAD) return null
        // a flood packet collects the repeaters it passed; a direct one carries those still to come
        val hops = if (route < 2) count else null
        val h = MeshDecoded(MeshNet.MESHCORE, MeshKind.OTHER, "c$type" + b.hex(), hops = hops)
        return when (type) {
            4 -> advert(h, b)
            5, 6 -> channel(h, type, b, channels)
            0, 1, 2, 8 -> if (b.size < 4 + 16 || (b.size - 4) % 16 != 0) null else h.copy(kind = MeshKind.ENCRYPTED, from = nodeHash(b.u8(1)), to = nodeHash(b.u8(0)))
            3 -> if (b.size < 4) null else h.copy(kind = MeshKind.ROUTING)
            7 -> if (b.size < 35 + 16 || (b.size - 35) % 16 != 0) null else h.copy(kind = MeshKind.ENCRYPTED, from = nodeKey(b.copyOfRange(1, 33)), to = nodeHash(b.u8(0)))
            9, 10, 11 -> h.copy(kind = MeshKind.ROUTING)
            15 -> h
            else -> null
        }
    }

    /** Devices are listed by the first bytes of their public key; other packets name only the first. */
    private fun nodeKey(pub: ByteArray) = pub.copyOf(6).hex()
    private fun nodeHash(first: Int) = String.format(Locale.ROOT, "%02x", first)

    private fun advert(h: MeshDecoded, b: ByteArray): MeshDecoded? {
        val base = 32 + 4 + 64
        if (b.size < base) return null
        var p = base
        var name: String? = null
        var lat: Double? = null
        var lon: Double? = null
        var kind = 0
        if (p < b.size) {
            val flags = b.u8(p++)
            kind = flags and 15
            if (flags and 0x10 != 0) {
                if (p + 8 > b.size) return null
                val la = b.le32(p).toInt() * 1e-6
                val lo = b.le32(p + 4).toInt() * 1e-6
                if (la in -90.0..90.0 && lo in -180.0..180.0 && (la != 0.0 || lo != 0.0)) { lat = la; lon = lo }
                p += 8
            }
            if (flags and 0x20 != 0) p += 2
            if (flags and 0x40 != 0) p += 2
            if (flags and 0x80 != 0 && p < b.size) name = String(b, p, b.size - p, Charsets.UTF_8).trimEnd('\u0000').ifBlank { null }
        }
        val role = when (kind) {
            2 -> tr("Repeater")
            3 -> tr("Raum-Server")
            4 -> tr("Sensor")
            else -> null
        }
        return h.copy(
            kind = MeshKind.NODE, dedupe = "c4" + b.copyOf(36).hex(), from = nodeKey(b),
            text = listOfNotNull(name, role).joinToString(" · ").ifEmpty { null },
            node = MeshNodeInfo(name = name, role = role, lat = lat, lon = lon),
        )
    }

    private fun channel(h: MeshDecoded, type: Int, b: ByteArray, channels: List<MeshChannel>): MeshDecoded? {
        if (b.size < 3 + 16 || (b.size - 3) % 16 != 0) return null
        for (c in channels.filter { it.net == MeshNet.MESHCORE } + PUBLIC) {
            val key = c.key.b
            if (channelHash(key) != b.u8(0)) continue
            val body = b.copyOfRange(3, b.size)
            val mac = Mac.getInstance("HmacSHA256").run { init(SecretKeySpec(key.copyOf(32), "HmacSHA256")); doFinal(body) }
            if (mac[0] != b[1] || mac[1] != b[2]) continue
            val t = Cipher.getInstance("AES/ECB/NoPadding").run { init(Cipher.DECRYPT_MODE, SecretKeySpec(key.copyOf(16), "AES")); doFinal(body) }
            if (type == 6) return h.copy(channel = c.name, text = tr("Daten"))
            // 4 bytes time, 1 byte kind (0: text), then "name: text", filled up with zeros
            if (t.u8(4) shr 2 != 0) return h.copy(channel = c.name)
            var end = 5
            while (end < t.size && t[end] != 0.toByte()) end++
            val s = String(t, 5, end - 5, Charsets.UTF_8)
            val cut = s.indexOf(": ")
            return h.copy(
                kind = MeshKind.TEXT, channel = c.name,
                fromName = if (cut in 1..40) s.substring(0, cut) else null, text = if (cut in 1..40) s.substring(cut + 2) else s,
            )
        }
        return h.copy(kind = MeshKind.ENCRYPTED, channel = tr("unbekannter Kanal {0}", nodeHash(b.u8(0))))
    }

    /** A channel link of the MeshCore app (meshcore://channel/add?name=…&secret=…); null when it is none. */
    fun parseLink(link: String): MeshChannel? {
        val s = link.trim()
        if (!s.startsWith("meshcore://channel/add?", true)) return null
        val q = s.substringAfter('?').split('&').associate { it.substringBefore('=') to runCatching { java.net.URLDecoder.decode(it.substringAfter('=', ""), "UTF-8") }.getOrDefault("") }
        val key = q["secret"]?.unhex()?.takeIf { it.size == 16 || it.size == 32 } ?: return null
        return MeshChannel(MeshNet.MESHCORE, q["name"].orEmpty().ifBlank { "MeshCore" }, Bytes(key))
    }

    /** The key of a channel entered by hand: hex or base64, or none for a name with # in front. */
    fun parseKey(name: String, s: String): ByteArray? {
        val t = s.trim()
        if (t.isEmpty()) return when {
            name.trim().startsWith("#") && name.trim().length > 1 -> hashtagKey(name.trim())
            name.trim().equals("Public", true) -> PUBLIC.key.b
            else -> null
        }
        return (t.takeIf { it.length == 32 || it.length == 64 }?.unhex() ?: Meshtastic.base64(t))?.takeIf { it.size == 16 || it.size == 32 }
    }
}
