// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import app.pocketspectra.AppLog
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import org.json.JSONObject

/** Registration, type and photo of an airframe (from adsbdb.com, photos by airport-data.com). */
data class AircraftInfo(
    val registration: String?,
    val type: String?,          // "Airbus A319 112"
    val icaoType: String?,
    val owner: String?,
    val country: String?,
    val photoUrl: String?,
    val thumbUrl: String?,
)

/** What the screen shows: with the lookup off, details stored earlier stay but no photo is loaded. */
fun shownInfos(infos: Map<String, AircraftInfo?>, online: Boolean): Map<String, AircraftInfo?> =
    if (online) infos else infos.mapValues { it.value?.copy(photoUrl = null, thumbUrl = null) }

/** Planned route for a callsign (scheduled flights only). */
data class RouteInfo(
    val airline: String?,
    val fromCode: String?, val fromCity: String?,
    val toCode: String?, val toCity: String?,
)

/**
 * Looks aircraft up online, one request at a time, and caches the answers:
 * airframes on disk (they practically never change), routes for the session.
 * Only when the user has turned the lookup on; the ICAO address and callsign of every received
 * aircraft are sent.
 */
class AircraftDb(private val ctx: Context, private val scope: CoroutineScope) {
    private val dir = File(ctx.filesDir, "aircraft_db").apply { mkdirs() }
    private val _infos = MutableStateFlow<Map<String, AircraftInfo?>>(emptyMap())
    val infos: StateFlow<Map<String, AircraftInfo?>> = _infos
    private val _routes = MutableStateFlow<Map<String, RouteInfo?>>(emptyMap())
    val routes: StateFlow<Map<String, RouteInfo?>> = _routes
    private val queue = Channel<Pair<String, String?>>(Channel.UNLIMITED)
    private val requested = HashSet<String>()
    @Volatile var enabled = false   // set from the stored choice (Radio.init, Radio.setAdsbOnline)

    init {
        scope.launch(Dispatchers.IO) {
            for ((hex, callsign) in queue) {
                if (!enabled) continue
                if (!app.pocketspectra.data.isOnline(ctx)) {
                    // no internet: forget the request so it is asked again once online
                    synchronized(this@AircraftDb) { requested.remove("$hex|${callsign ?: ""}") }
                    continue
                }
                if (!_infos.value.containsKey(hex)) loadInfo(hex)
                if (callsign != null && !_routes.value.containsKey(callsign)) loadRoute(callsign)
                delay(250)  // be gentle with a free service
            }
        }
    }

    /** Asks for details of an aircraft (no-op if already known or queued). */
    @Synchronized
    fun request(hex: String, callsign: String?) {
        if (!enabled) return
        val key = "$hex|${callsign ?: ""}"
        if (!requested.add(key)) return
        // disk cache first, without network
        if (!_infos.value.containsKey(hex)) {
            val f = File(dir, "$hex.json")
            if (f.exists()) runCatching { _infos.update { it + (hex to parseInfo(JSONObject(f.readText()))) } }
        }
        val cs = callsign?.trim()?.takeIf { it.length >= 3 }
        if (_infos.value.containsKey(hex) && (cs == null || _routes.value.containsKey(cs))) return
        queue.trySend(hex to cs)
    }

    /** Fetches airframe data by ICAO address (adsbdb.com) and stores it in the disk cache. */
    private fun loadInfo(hex: String) {
        val (code, body) = get("https://api.adsbdb.com/v0/aircraft/$hex") ?: return
        val info = when (code) {
            200 -> runCatching { JSONObject(body).getJSONObject("response").getJSONObject("aircraft") }.getOrNull()
                ?.let { o -> runCatching { File(dir, "$hex.json").writeText(o.toString()) }; parseInfo(o) }
            else -> null  // unknown airframe (military, new, ...): remember that, do not ask again
        }
        _infos.update { it + (hex to info) }
    }

    /** Fetches the route for a callsign (adsbdb.com); cached for the session only. */
    private fun loadRoute(callsign: String) {
        val (code, body) = get("https://api.adsbdb.com/v0/callsign/$callsign") ?: return
        val route = if (code == 200) runCatching {
            val r = JSONObject(body).getJSONObject("response").getJSONObject("flightroute")
            val o = r.optJSONObject("origin")
            val d = r.optJSONObject("destination")
            RouteInfo(
                r.optJSONObject("airline")?.optString("name")?.ifEmpty { null },
                o?.optString("iata_code")?.ifEmpty { null }, o?.optString("municipality")?.ifEmpty { null },
                d?.optString("iata_code")?.ifEmpty { null }, d?.optString("municipality")?.ifEmpty { null },
            )
        }.getOrNull() else null
        _routes.update { it + (callsign to route) }
    }

    /** Reads registration, type, operator and photo URL from the adsbdb answer. */
    private fun parseInfo(o: JSONObject): AircraftInfo {
        fun s(k: String) = o.optString(k).takeIf { it.isNotBlank() && it != "null" }
        val manu = s("manufacturer")
        val type = s("type")
        return AircraftInfo(
            registration = s("registration"),
            type = listOfNotNull(manu, type?.removePrefix(manu ?: "")?.trim()).joinToString(" ").ifEmpty { null },
            icaoType = s("icao_type"),
            owner = s("registered_owner"),
            country = s("registered_owner_country_name"),
            photoUrl = s("url_photo"),
            thumbUrl = s("url_photo_thumbnail"),
        )
    }

    /** HTTP GET; returns (status, body) or null on network failure. */
    private fun get(url: String): Pair<Int, String>? = runCatching {
        val c = URL(url).openConnection() as HttpURLConnection
        c.connectTimeout = 8000
        c.readTimeout = 8000
        c.setRequestProperty("User-Agent", "PocketSpectra-Android")
        c.setRequestProperty("Accept", "application/json")
        try {
            val code = c.responseCode
            val body = (if (code in 200..299) c.inputStream else c.errorStream)?.bufferedReader()?.readText() ?: ""
            code to body
        } finally {
            c.disconnect()
        }
    }.onFailure { AppLog.w("Flugzeugdaten nicht abrufbar: ${it.message}") }.getOrNull()
}
