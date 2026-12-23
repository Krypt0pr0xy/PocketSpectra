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

    /** What a redirect from a photo host may name: another host, or the same one without TLS. */
    @Test fun aRedirectElsewhereIsNotFollowed() {
        for (url in listOf("https://evil.example/x.jpg", "http://www.airport-data.com/x.jpg", "https://airport-data.com.evil.example/x.jpg", "http://192.168.1.1/")) {
            assertThrows(url, IOException::class.java) { photoHostGuard.intercept(chain(url)) }
        }
        assertEquals("nothing sent", 0, sent)
    }
}
