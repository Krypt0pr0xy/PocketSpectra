// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.util.concurrent.atomic.AtomicInteger

/**
 * The scanner keeps from stopping on a line it can never use (the stick's own clock harmonic, a
 * charger) without removing anything from a signal: a search whose activity check fails on a
 * channel in consecutive sweeps skips it for a while and checks it again later; a scan with a
 * manual threshold locks a strong unmodulated carrier as «Störträger», like the automatic squelch.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class ScannerLockoutTest {
    private val fake = FakeEngine()
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private val line = 403_200_000L  // 14 x 28.8 MHz, inside the sonde band
    private val rate = 1_920_000
    private var frame = 0

    private val host = object : Scanner.Host {
        override fun onWindow(center: Long) {}
        override fun onListen(ch: ScanChannel, center: Long) {}
        override fun onScanStopped() {}
    }

    private var engineBefore: EngineApi? = null

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        fake.answers["sampleRate"] = { rate }
        // a strong narrow line at [line], noise elsewhere; the scanner's window puts it 666 kHz
        // below the centre (Scanner.plan)
        fake.answers["peekSpectrum"] = { a ->
            val out = a[0] as FloatArray
            val n = out.size
            val center = line + (rate * 0.40).toLong() - 101_000 - 1_000
            val k = ((line - center) / (rate.toDouble() / n) + n / 2).toInt()
            for (i in out.indices) out[i] = if (kotlin.math.abs(i - k) <= 3) -60f else -100f
            ++frame
        }
    }

    @After fun tearDown() {
        scope.cancel()
        engineBefore?.let { Engine.impl = it }
        listOf("sampleRate", "peekSpectrum", "scanDetect").forEach { fake.answers.remove(it) }
    }

    private fun waitFor(ms: Long, cond: () -> Boolean): Boolean {
        val end = System.currentTimeMillis() + ms
        while (System.currentTimeMillis() < end) { if (cond()) return true; Thread.sleep(20) }
        return cond()
    }

    @Test fun searchSkipsALineForAWhileAndChecksItAgain() {
        val checks = AtomicInteger()
        val activity = object : Scanner.Activity {
            override suspend fun verify(): Boolean { checks.incrementAndGet(); return false }
            override fun active() = false
            override val recordUnverified get() = true
        }
        val s = Scanner(scope)
        s.skipBaseMs = 2_000
        val chs = listOf(ScanChannel(line, Demod.NFM, 15_000), ScanChannel(line + 300_000, Demod.NFM, 15_000))
        s.start(chs, true, 10f, 500, host, activity)
        assertTrue("skipped after the second failed check", waitFor(10_000) { line in s.state.value.skipped })
        val atSkip = checks.get()
        assertEquals("two checks in consecutive sweeps", 2, atSkip)
        assertTrue("not locked for good, not a carrier", line !in s.state.value.locked && line !in s.state.value.carriers)
        Thread.sleep(1_000)
        assertEquals("not checked while skipped", atSkip, checks.get())
        // after the skip it is checked again (a real station is always found eventually)
        assertTrue("checked again after the skip", waitFor(5_000) { checks.get() > atSkip })
        assertTrue("skipped again, now for twice as long", waitFor(10_000) { line in s.state.value.skipped })
        // "Freigeben": checked again from the next sweep on
        val atRelease = checks.get()
        s.releaseSkipped()
        assertTrue(s.state.value.skipped.isEmpty())
        assertTrue("checked again after release", waitFor(5_000) { checks.get() > atRelease })
        assertTrue("skipped once more", waitFor(10_000) { line in s.state.value.skipped })
        s.stop()
        // a new search starts with nothing skipped: the line is checked again at once
        val atRestart = checks.get()
        s.start(chs, true, 10f, 500, host, activity)
        assertTrue("nothing skipped at the start", s.state.value.skipped.isEmpty())
        assertTrue("checked again right after the new start", waitFor(1_000) { checks.get() > atRestart })
        s.stop()
    }

    @Test fun failuresCountOnlyInConsecutiveSweepsAndSkipsGrowToACap() {
        // two failures in consecutive sweeps: skipped for the base time
        val a = failedCheck(null, 5, 2, 0, 60_000, 480_000)
        assertEquals(1, a.fails)
        val b = failedCheck(a, 6, 2, 1_000, 60_000, 480_000)
        assertEquals(0, b.fails)
        assertEquals(61_000, b.until)
        // a failure after a gap of a sweep starts again at one
        val c = failedCheck(a, 7, 2, 1_000, 60_000, 480_000)
        assertEquals(1, c.fails)
        // a sonde needs three
        val d = failedCheck(failedCheck(null, 1, 3, 0, 60_000, 480_000), 2, 3, 0, 60_000, 480_000)
        assertEquals(2, d.fails)
        // every further skip doubles, up to the cap: 1, 2, 4, 8, 8 minutes
        var st: SkipState? = null
        val lengths = (1..5).map { k ->
            st = failedCheck(failedCheck(st, 10L * k, 2, 0, 60_000, 480_000), 10L * k + 1, 2, 0, 60_000, 480_000)
            st!!.until
        }
        assertEquals(listOf(60_000L, 120_000L, 240_000L, 480_000L, 480_000L), lengths)
    }

    @Test fun manualThresholdLocksAnUnmodulatedCarrier() {
        // the detector (NFM): present, unmodulated, quality 1; a new decision every call
        val seq = AtomicInteger()
        fake.answers["scanDetect"] = { floatArrayOf(1f, 1f, 0f, seq.incrementAndGet().toFloat()) }
        val s = Scanner(scope)
        s.start(listOf(ScanChannel(line, Demod.NFM, 12_500)), false, 10f, 500, host)
        assertTrue("locked as a carrier on the second visit", waitFor(20_000) { line in s.state.value.carriers })
        s.stop()
        assertTrue(line in s.state.value.locked)
    }
}
