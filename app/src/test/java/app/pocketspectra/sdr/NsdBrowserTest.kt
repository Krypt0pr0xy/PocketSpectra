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
 * or answers that come after the stop are dropped. An announced server is listed only in the
 * own private subnet, with its name cleaned.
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
        val b = NsdBrowser(dns, { true }, { listed += it })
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
        val b = NsdBrowser(dns, { true }, { listed.countDown() })
        b.start()
        dns.found!!("service")
        assertTrue(dns.resolving.await(2, TimeUnit.SECONDS))
        dns.answer!!(pi)
        assertTrue(listed.await(2, TimeUnit.SECONDS))
        b.stop()
        assertTrue(b.awaitStopped(2_000))
        assertEquals(emptyList<Throwable>(), uncaught.toList())
    }

    /** Resolves each announcement in turn with the given answers; returns what was listed. */
    private fun listedFor(answers: List<Resolved>): List<FoundServer> {
        val own = InetAddress.getByName("192.168.1.5").address
        val listed = Collections.synchronizedList(mutableListOf<FoundServer>())
        val resolved = CountDownLatch(answers.size)
        val dns = object : Dnssd {
            override fun browse(type: String, found: (Any) -> Unit, failed: () -> Unit): Boolean { answers.forEach { found(it) }; return true }
            override fun stopBrowse() {}
            override fun resolve(service: Any, done: (Resolved?) -> Unit) { done(service as Resolved); resolved.countDown() }
        }
        val b = NsdBrowser(dns, { ScanPlan.allows(own, 24, it.address) }, { listed += it })
        b.start()
        assertTrue(resolved.await(2, TimeUnit.SECONDS))
        b.stop()
        assertTrue(b.awaitStopped(2_000))
        return listed.toList()
    }

    @Test fun onlyTheOwnPrivateSubnetIsListed() {
        fun at(vararg a: String) = Resolved("x", a.map { InetAddress.getByName(it) }, 1234)
        val out = listOf(at("203.0.113.5"), at("127.0.0.1"), at("169.254.1.2"), at("192.168.2.7"), at("10.0.0.3"), at("192.168.1.5"), at("192.168.1.0"), at("192.168.1.255"))
        assertEquals(emptyList<FoundServer>(), listedFor(out))
        val listed = listedFor(listOf(Resolved("Wohnzimmer\u202E Pi\n\u0007", listOf(InetAddress.getByName("fe80::1"), InetAddress.getByName("8.8.8.8"), InetAddress.getByName("192.168.1.20")), 1234)))
        assertEquals(listOf("192.168.1.20:1234"), listed.map { it.address })
        assertEquals("Wohnzimmer Pi", listed.single().name)
    }

    @Test fun stopWithoutStartStopsNothing() {
        val dns = FakeDnssd()
        val b = NsdBrowser(dns, { true }, { })
        b.stop()
        b.start()
        assertEquals(0, dns.stops)
        assertEquals(null, dns.found)
    }
}
