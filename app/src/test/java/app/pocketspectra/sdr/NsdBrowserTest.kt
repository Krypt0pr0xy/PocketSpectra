// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import java.net.InetAddress
import java.util.Collections
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * DNS-SD browsing against a fake NsdManager: a search stopped while a resolve is pending ends
 * without an exception on any thread, the browsing is stopped exactly once, and announcements
 * or answers that come after the stop are dropped.
 */
class NsdBrowserTest {
    private class FakeDnssd : Dnssd {
        var found: ((Any) -> Unit)? = null
        var stops = 0
        val resolving = CountDownLatch(1)
        @Volatile var answer: ((Resolved?) -> Unit)? = null
        override fun browse(type: String, found: (Any) -> Unit, failed: () -> Unit): Boolean { this.found = found; return true }
        override fun stopBrowse() { stops++ }
        override fun resolve(service: Any, done: (Resolved?) -> Unit) { answer = done; resolving.countDown() }
    }

    private val uncaught = Collections.synchronizedList(mutableListOf<Throwable>())
    private var oldHandler: Thread.UncaughtExceptionHandler? = null

    @Before fun catchThreadDeaths() {
        oldHandler = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { _, e -> uncaught += e }
    }

    @After fun restore() = Thread.setDefaultUncaughtExceptionHandler(oldHandler)

    private val pi = Resolved("pi", listOf(InetAddress.getByName("192.168.1.20")), 1234)

    @Test fun stopWhileAResolveIsPending() {
        val dns = FakeDnssd()
        val listed = Collections.synchronizedList(mutableListOf<FoundServer>())
        val b = NsdBrowser(dns, { listed += it })
        b.start()
        dns.found!!("service")
        assertTrue("resolve started", dns.resolving.await(2, TimeUnit.SECONDS))
        b.stop()
        b.stop()
        assertTrue("resolve thread ended", b.awaitStopped(2_000))
        assertEquals("stopped once", 1, dns.stops)
        // the answer and a further announcement arrive after the stop
        dns.answer!!(pi)
        dns.found!!("another")
        assertEquals(emptyList<FoundServer>(), listed)
        assertEquals(emptyList<Throwable>(), uncaught.toList())
    }

    @Test fun answerBeforeTheStopIsListed() {
        val dns = FakeDnssd()
        val listed = CountDownLatch(1)
        val b = NsdBrowser(dns, { listed.countDown() })
        b.start()
        dns.found!!("service")
        assertTrue(dns.resolving.await(2, TimeUnit.SECONDS))
        dns.answer!!(pi)
        assertTrue(listed.await(2, TimeUnit.SECONDS))
        b.stop()
        assertTrue(b.awaitStopped(2_000))
        assertEquals(emptyList<Throwable>(), uncaught.toList())
    }

    @Test fun stopWithoutStartStopsNothing() {
        val dns = FakeDnssd()
        val b = NsdBrowser(dns, { })
        b.stop()
        b.start()
        assertEquals(0, dns.stops)
        assertEquals(null, dns.found)
    }
}
