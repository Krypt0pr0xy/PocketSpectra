// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import java.io.IOException
import java.lang.reflect.Proxy
import okhttp3.Interceptor
import okhttp3.Protocol
import okhttp3.Request
import okhttp3.Response
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

/**
 * The image loader's guard ([photoHostGuard], a network interceptor: it sees every request, also
 * the one a redirect leads to): a known photo host over https goes out, anything else does not.
 */
class PhotoHostGuardTest {
    private var sent = 0

    /** A chain that holds [url] as the request about to go out and answers 200 when it is let through. */
    private fun chain(url: String): Interceptor.Chain {
        val request = Request.Builder().url(url).build()
        return Proxy.newProxyInstance(Interceptor.Chain::class.java.classLoader, arrayOf(Interceptor.Chain::class.java)) { _, m, _ ->
            when (m.name) {
                "request" -> request
                "proceed" -> { sent++; Response.Builder().request(request).protocol(Protocol.HTTP_1_1).code(200).message("OK").build() }
                else -> throw UnsupportedOperationException(m.name)
            }
        } as Interceptor.Chain
    }

    @Test fun knownPhotoHostsGoOut() {
        assertEquals(200, photoHostGuard.intercept(chain("https://www.airport-data.com/images/x.jpg")).code)
        assertEquals(200, photoHostGuard.intercept(chain("https://t.plnspttrs.net/1/2_280.jpg")).code)
        assertEquals(2, sent)
    }

    /** An address OkHttp takes but java.net.URI does not (a "|" in the query) is checked by its host, not refused. */
    @Test fun aQueryJavaNetUriRefusesGoesOut() {
        val url = "https://t.plnspttrs.net/1/2_280.jpg?v=a|b"
        assertThrows(java.net.URISyntaxException::class.java) { java.net.URI(url) }
        assertEquals(200, photoHostGuard.intercept(chain(url)).code)
        assertThrows(IOException::class.java) { photoHostGuard.intercept(chain("https://evil.example/x.jpg?v=a|b")) }
        assertEquals(1, sent)
    }

    /** What a redirect from a photo host may name: another host, or the same one without TLS. */
    @Test fun aRedirectElsewhereIsNotFollowed() {
        for (url in listOf("https://evil.example/x.jpg", "http://www.airport-data.com/x.jpg", "https://airport-data.com.evil.example/x.jpg", "http://192.168.1.1/")) {
            assertThrows(url, IOException::class.java) { photoHostGuard.intercept(chain(url)) }
        }
        assertEquals("nothing sent", 0, sent)
    }
}
