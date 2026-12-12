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
 * The scanner locks out a line it can never use (the stick's own clock harmonic, a charger) without
 * removing anything from a signal: a search whose activity check fails on the same channel twice in
 * a row, and a scan with a manual threshold on a strong unmodulated carrier, lock it as
 * «Störträger», releasable like the carriers the automatic squelch learns.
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

    @Test fun searchLocksALineItsCheckRejectsTwiceInARow() {
        val checks = AtomicInteger()
        val activity = object : Scanner.Activity {
            override suspend fun verify(): Boolean { checks.incrementAndGet(); return false }
            override fun active() = false
            override val recordUnverified get() = true
        }
        val s = Scanner(scope)
        val chs = listOf(ScanChannel(line, Demod.NFM, 15_000), ScanChannel(line + 300_000, Demod.NFM, 15_000))
        s.start(chs, true, 10f, 500, host, activity)
        assertTrue("locked after the second failed check", waitFor(10_000) { line in s.state.value.carriers })
        val atLock = checks.get()
        Thread.sleep(1_500)
        s.stop()
        assertEquals("two checks, then never again", 2, atLock)
        assertEquals("not looked at again once locked", atLock, checks.get())
        assertTrue(line in s.state.value.locked && s.state.value.hits.any { it.freq == line && it.carrier })
        // released like a learnt carrier: checked again
        s.release(line)
        s.start(chs, true, 10f, 500, host, activity)
        assertTrue("checked again after release", waitFor(10_000) { checks.get() > atLock })
        s.stop()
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
