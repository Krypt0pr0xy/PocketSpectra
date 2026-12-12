// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.update

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.URL
import java.net.URLConnection
import java.net.URLStreamHandler
import java.security.cert.Certificate
import javax.net.ssl.HttpsURLConnection

/** What the update check sends, and the offer of the check at start across a rotation. */
class UpdaterTest {
    /** A connection that answers 404 and remembers the request headers. */
    private class Recording(u: URL) : HttpsURLConnection(u) {
        override fun connect() {}
        override fun disconnect() {}
        override fun usingProxy() = false
        override fun getResponseCode() = 404
        override fun getHeaderField(name: String?): String? = null
        override fun getCipherSuite() = ""
        override fun getLocalCertificates(): Array<Certificate>? = null
        override fun getServerCertificates(): Array<Certificate> = emptyArray()
    }

    @Test fun sendsTheAppsOwnUserAgent() {
        var conn: Recording? = null
        val handler = object : URLStreamHandler() {
            override fun openConnection(u: URL): URLConnection = Recording(u).also { conn = it }
        }
        Updater.httpsFetcher.get(URL(null, Updater.VERSION_URL, handler)).close()
        // not Android's default with Android version, device model and build ID
        assertEquals("PocketSpectra-Android", conn!!.getRequestProperty("User-Agent"))
    }

    @Test fun versionUrlCarriesNoClock() {
        val a = Updater.versionUrl().toString()
        val b = Updater.versionUrl().toString()
        assertTrue(a.startsWith(Updater.VERSION_URL + "?n="))
        assertFalse(a.contains("t="))
        // random, not derived from the time: two in the same millisecond differ
        assertNotEquals(a, b)
        assertTrue(a.substringAfter("?n=").all { it.isLetterOrDigit() })
    }

    @Test fun startOfferStaysUntilAnswered() {
        val r = Release(11600, "1.16.0", "abc1234", "a".repeat(64), 1000, "https://raw.githubusercontent.com/x/y/apk/PocketSpectra.apk")
        val o = StartOffer()
        assertNull(o.flow.value)
        o.offer(r)
        // the screen recreated by a rotation reads it again
        assertEquals(r, o.flow.value)
        assertEquals(r, o.flow.value)
        o.answered()
        assertNull(o.flow.value)
    }
}
