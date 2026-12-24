// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import okhttp3.Request
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.InetAddress
import java.net.ServerSocket
import kotlin.concurrent.thread

/** The aircraft photos (Coil) name the app like the other requests, not OkHttp's own agent with its version. */
class AppHttpClientTest {
    @Test fun sendsTheAppsUserAgent() {
        ServerSocket(0, 1, InetAddress.getLoopbackAddress()).use { server ->
            var headers = emptyList<String>()
            val t = thread {
                server.accept().use { s ->
                    val r = s.getInputStream().bufferedReader()
                    headers = generateSequence { r.readLine() }.takeWhile { it.isNotEmpty() }.toList()
                    s.getOutputStream().write("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".toByteArray())
                }
            }
            appHttpClient().newCall(Request.Builder().url("http://127.0.0.1:${server.localPort}/photo.jpg").build()).execute().close()
            t.join(5000)
            val agents = headers.filter { it.startsWith("User-Agent:", ignoreCase = true) }
            assertEquals(listOf("User-Agent: PocketSpectra-Android"), agents)
        }
    }

    @Test fun appIsCoilsImageLoaderFactory() {
        assertTrue(coil.ImageLoaderFactory::class.java.isAssignableFrom(PocketSpectraApp::class.java))
    }
}
