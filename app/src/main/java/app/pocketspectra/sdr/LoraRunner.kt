// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.AppLog
import app.pocketspectra.mesh.LoraConfig
import app.pocketspectra.mesh.LoraFrame
import app.pocketspectra.mesh.LoraSetting
import app.pocketspectra.mesh.MeshDecoder
import app.pocketspectra.mesh.MeshKind
import app.pocketspectra.mesh.MeshNet
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** One packet for the lists; [copies]: how often it was heard (repeaters send it again). */
data class MeshPacket(
    val id: Long,
    val time: Long,
    val net: MeshNet,
    val kind: MeshKind,
    val set: LoraSetting,
    val snrDb: Float,
    /** Sender: key of its device and the name known when the packet came. */
    val from: String?,
    val fromName: String?,
    val to: String?,
    val toName: String?,
    val hops: Int?,
    val channel: String?,
    val text: String?,
    val viaInternet: Boolean,
    val size: Int,
    val copies: Int = 1,
)

/** A device heard; everything but [key], [net] and the counts may be unknown. */
data class MeshNode(
    val key: String,
    val net: MeshNet,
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
    val lastSeen: Long = 0,
    val packets: Int = 0,
    /** Repeaters between it and here, and the SNR of the packet heard last: the device's own only with 0 hops. */
    val hops: Int? = null,
    val snrDb: Float? = null,
    val distanceKm: Double? = null,
) {
    val title: String get() = name ?: key
}

/** Counts of the receiver since the start: [starts] frames begun, [headers] of them with a readable header; [tooSlow]: the phone lost samples lately. */
data class LoraStats(val starts: Long = 0, val headers: Long = 0, val good: Long = 0, val bad: Long = 0, val nets: Map<MeshNet, Int> = emptyMap(), val tooSlow: Boolean = false)

/** Polls the native LoRa receiver, reads its packets and keeps messages, devices and packets (in memory only). */
class LoraRunner(private val scope: CoroutineScope, private val config: () -> LoraConfig) {
    private val _packets = MutableStateFlow<List<MeshPacket>>(emptyList())
    /** Every packet, newest first (at most [MAX_PACKETS]). */
    val packets: StateFlow<List<MeshPacket>> = _packets
    private val _messages = MutableStateFlow<List<MeshPacket>>(emptyList())
    /** The readable text messages, newest first (at most [MAX_PACKETS]). */
    val messages: StateFlow<List<MeshPacket>> = _messages
    private val _nodes = MutableStateFlow<List<MeshNode>>(emptyList())
    /** Devices, heard last first (at most [MAX_NODES]). */
    val nodes: StateFlow<List<MeshNode>> = _nodes
    private val _stats = MutableStateFlow(LoraStats())
    val stats: StateFlow<LoraStats> = _stats
    var home: Pair<Double, Double>? = null
        private set
    private var job: Job? = null
    private var nextId = 0L
    private var notes = 0
    /** The packets heard lately by their content: a repeated one raises the count of the first. */
    private val seen = LinkedHashMap<String, Long>()

    /** Starts polling; the lists stay, the counts begin anew (as the native receiver does). */
    fun start(home: Pair<Double, Double>?) {
        stop()
        this.home = home
        _stats.value = LoraStats()
        notes = 0
        job = scope.launch {
            var dropped = Engine.overruns()
            var droppedAt = 0L
            while (isActive) {
                pollRound("LORA") { handle(String(Engine.loraPoll(), Charsets.ISO_8859_1)) }
                val o = Engine.overruns()
                val now = System.currentTimeMillis()
                if (o > dropped) droppedAt = now
                dropped = o
                _stats.value = _stats.value.copy(tooSlow = droppedAt > 0 && now - droppedAt < 10_000)
                delay(400)
            }
        }
    }

    fun stop() {
        job?.cancel()
        job = null
    }

    @Synchronized
    fun clear() {
        _packets.value = emptyList()
        _messages.value = emptyList()
        _nodes.value = emptyList()
        seen.clear()
    }

    /** One answer of jni.cpp loraPoll: the counts, then the packets, records separated by 0x1E. */
    @Synchronized
    internal fun handle(raw: String, now: Long = System.currentTimeMillis()) {
        val r = raw.split('\u001e')
        val c = r[0].split('\u001f').map { it.toLongOrNull() ?: 0L }
        if (c.size < 4) return
        // for the error report: strong preambles without a packet, no contents; at most [MAX_NOTES] lines per start
        r[0].split('\u001f').getOrNull(4)?.takeIf { it.isNotEmpty() && notes < MAX_NOTES }?.let { notes++; AppLog.i("LoRa: $it") }
        val nets = HashMap(_stats.value.nets)
        for (rec in r.drop(1)) {
            // without a right checksum nothing of it is certain, not even the network
            val f = LoraFrame.parse(rec)?.takeIf { it.crcOk == true } ?: continue
            val net = take(f, now)
            nets[net] = (nets[net] ?: 0) + 1
        }
        _stats.value = LoraStats(c[0], c[1], c[2], c[3], nets, _stats.value.tooSlow)
    }

    private fun take(f: LoraFrame, now: Long): MeshNet {
        val d = MeshDecoder.decode(f, config().channels)
        val known = seen[d.dedupe]
        if (known != null) {
            fun again(l: List<MeshPacket>) = l.map { if (it.id == known) it.copy(copies = it.copies + 1) else it }
            _packets.value = again(_packets.value)
            if (_messages.value.any { it.id == known }) _messages.value = again(_messages.value)
            return d.net
        }
        val id = ++nextId
        seen[d.dedupe] = id
        if (seen.size > 2 * MAX_PACKETS) seen.remove(seen.keys.first())
        // a MeshCore packet names its ends by one byte only: no device of its own in the list
        val key = d.from?.takeIf { d.net != MeshNet.MESHCORE || it.length > 2 }
        if (key != null) update(key, d, f, now)
        val p = MeshPacket(
            id, now, d.net, d.kind, f.set, f.snrDb, d.from, d.fromName ?: d.from?.let { nameOf(d.net, it) }, d.to, d.to?.let { nameOf(d.net, it) },
            d.hops, d.channel, d.text, d.viaInternet, f.data.size,
        )
        _packets.value = (listOf(p) + _packets.value).take(MAX_PACKETS)
        if (p.kind == MeshKind.TEXT && p.text != null) _messages.value = (listOf(p) + _messages.value).take(MAX_PACKETS)
        return d.net
    }

    /** Name of a device; for MeshCore's one byte only when exactly one device heard has it. */
    private fun nameOf(net: MeshNet, key: String): String? {
        val l = _nodes.value.filter { it.net == net && if (net == MeshNet.MESHCORE) it.key.startsWith(key) else it.key == key }
        return l.singleOrNull()?.name
    }

    private fun update(key: String, d: app.pocketspectra.mesh.MeshDecoded, f: LoraFrame, now: Long) {
        val old = _nodes.value.firstOrNull { it.net == d.net && it.key == key } ?: MeshNode(key, d.net)
        val n = d.node
        val moved = n?.lat != null && n.lon != null
        val lat = if (moved) n?.lat else old.lat
        val lon = if (moved) n?.lon else old.lon
        val new = old.copy(
            name = n?.name ?: old.name, short = n?.short ?: old.short, role = if (d.kind == MeshKind.NODE) n?.role else old.role,
            lat = lat, lon = lon, altM = if (moved) n?.altM else old.altM, battery = n?.battery ?: old.battery, voltage = n?.voltage ?: old.voltage,
            sensors = n?.sensors ?: old.sensors, comment = n?.comment ?: old.comment, lastSeen = now, packets = old.packets + 1,
            hops = d.hops, snrDb = f.snrDb,
            distanceKm = if (lat != null && lon != null) home?.let { AprsParser.distKm(it.first, it.second, lat, lon) } else null,
        )
        _nodes.value = (listOf(new) + _nodes.value.filter { it.net != d.net || it.key != key }).take(MAX_NODES)
    }

    companion object {
        const val MAX_PACKETS = 500
        const val MAX_NODES = 1000
        private const val MAX_NOTES = 60
    }
}
