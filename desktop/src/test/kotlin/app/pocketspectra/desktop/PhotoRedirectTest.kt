// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import coil.compose.httpBytes
import com.sun.net.httpserver.HttpServer
import java.net.InetSocketAddress
import kotlin.test.AfterTest
import kotlin.test.BeforeTest
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertNull

/**
 * The Linux edition's image loader follows a redirect only where it is allowed to (the aircraft
 * photos: https on a known photo host). A local server stands in: /a redirects to /b, /b has the
 * picture, /loop redirects to itself.
 */
class PhotoRedirectTest {
    private lateinit var server: HttpServer
    private var base = ""
    private val asked = mutableListOf<String>()

    @BeforeTest fun start() {
        server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        fun redirect(from: String, to: String) = server.createContext(from) { x ->
            synchronized(asked) { asked += from }
            x.responseHeaders.add("Location", to); x.sendResponseHeaders(302, -1); x.close()
        }
        redirect("/a", "/b")
        redirect("/loop", "/loop")
        server.createContext("/b") { x ->
            synchronized(asked) { asked += "/b" }
            x.sendResponseHeaders(200, 3); x.responseBody.use { it.write(byteArrayOf(1, 2, 3)) }
        }
        server.start()
        base = "http://127.0.0.1:${server.address.port}"
    }

    @AfterTest fun stop() = server.stop(0)

    @Test fun noRedirect() = assertContentEquals(byteArrayOf(1, 2, 3), httpBytes("$base/b") { false })

    @Test fun anAllowedRedirectIsFollowed() {
        val seen = mutableListOf<String>()
        assertContentEquals(byteArrayOf(1, 2, 3), httpBytes("$base/a") { seen += it; true })
        assertEquals(listOf("$base/b"), seen)  // the check gets the whole address the redirect names
    }

    @Test fun aRedirectElsewhereIsNotFollowed() {
        assertNull(httpBytes("$base/a") { false })
        assertEquals(listOf("/a"), asked)  // the second address was never contacted
    }

    @Test fun aLoopEnds() {
        assertNull(httpBytes("$base/loop") { true })
        assertEquals(6, asked.size)
    }
}
