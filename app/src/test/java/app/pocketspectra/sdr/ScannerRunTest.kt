// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod
import app.pocketspectra.i18n.tr
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * The scan loop against a fake engine: a pass with nothing to measure waits, the pass time is that
 * of a whole pass, a stop or a second start is not overtaken by the scan that was running, a stop
 * does not let the scan tune a skipped channel once more, the level is measured at the centre the
 * stick really has, and [Scanner.signal] follows what is heard.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class ScannerRunTest {
    private val fake = FakeEngine()
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private val rate = 1_920_000
    private val a = 403_200_000L
    /** in the next stick window, at the same place in it as [a] in the first */
    private val b = a + 3_000_000
    /** where the scanner's plan puts the stick for a window that starts with [first] */
    private fun planned(first: Long) = first + (rate * 0.40).toLong() - 101_000 - 1_000
    private var frame = 0
    /** offsets from the stick centre (Hz) that carry a strong narrow line; noise elsewhere */
    @Volatile private var lines = listOf(a - planned(a))
    private val events = java.util.Collections.synchronizedList(mutableListOf<String>())
    private val centers = java.util.Collections.synchronizedList(mutableListOf<Long>())

    private val host = object : Scanner.Host {
        override fun onWindow(center: Long) { events += "window"; centers += center }
        override fun onListen(ch: ScanChannel, center: Long) { events += "listen"; centers += center }
        override fun onScanStopped() { events += "stopped" }
    }

    private fun never(fails: Int = 2) = object : Scanner.Activity {
        override suspend fun verify() = false
        override fun active() = false
        override val failsToSkip get() = fails
    }

    private var engineBefore: EngineApi? = null

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        fake.answers["sampleRate"] = { rate }
        fake.answers["peekSpectrum"] = { args ->
            val out = args[0] as FloatArray
            val n = out.size
            val bins = lines.map { (it / (rate.toDouble() / n) + n / 2).toInt() }
            for (i in out.indices) out[i] = if (bins.any { kotlin.math.abs(i - it) <= 3 }) -60f else -100f
            ++frame
        }
    }

    @After fun tearDown() {
        scope.cancel()
        engineBefore?.let { Engine.impl = it }
    }

    private fun waitFor(ms: Long, cond: () -> Boolean): Boolean {
        val end = System.currentTimeMillis() + ms
        while (System.currentTimeMillis() < end) { if (cond()) return true; Thread.sleep(10) }
        return cond()
    }

    /** Like [waitFor], without sleeping: sees a value the moment it is set. */
    private fun spinFor(ms: Long, cond: () -> Boolean): Boolean {
        val end = System.nanoTime() + ms * 1_000_000
        while (System.nanoTime() < end) { if (cond()) return true; Thread.onSpinWait() }
        return cond()
    }

    private fun nfm(hz: Long) = ScanChannel(hz, Demod.NFM, 12_500)

    /** Two windows whose channels are all skipped: the scan says so and waits instead of running in a tight loop. */
    @Test fun aPassWithNothingToMeasureWaitsAndSaysSo() {
        val s = Scanner(scope)
        s.start(listOf(nfm(a), nfm(b)), true, 10f, 500, host, never(fails = 1))
        assertTrue("both skipped", waitFor(10_000) { s.state.value.skipped == setOf(a, b) })
        assertTrue("status: ${s.state.value.status}", waitFor(2_000) { s.state.value.status == tr("Alle Kanäle gesperrt oder übersprungen") })
        assertNull("no channel shown as heard", s.state.value.current)
        // nothing is asked of the engine while there is nothing to measure
        Thread.sleep(300)
        val calls = fake.calls.size
        Thread.sleep(500)
        assertEquals(calls, fake.calls.size)
        assertTrue(s.running)
        s.stop()
    }

    /** "Durchlauf": the time of a pass over all windows, not of the look back at the first window for a second busy channel. */
    @Test fun passTimeIsThatOfAWholePass() {
        val slow = object : Scanner.Activity {
            override suspend fun verify(): Boolean { kotlinx.coroutines.delay(400); return false }
            override fun active() = false
            override val failsToSkip get() = 1_000
        }
        val s = Scanner(scope)
        s.start(listOf(nfm(a), nfm(b)), true, 10f, 500, host, slow)
        val seen = sortedSetOf<Long>()
        waitFor(5_000) { seen += s.state.value.sweepMs; false }
        s.stop()
        // a pass holds two checks of 400 ms; the first value is the time since the start (about 0)
        assertTrue("pass times $seen", seen.any { it >= 800 })
        assertTrue("pass times $seen", seen.none { it in 100..799 })
    }

    /** A stop while the scan retunes: the scan's retune and what it tells the host land before the stop puts the receiver back. */
    @Test fun aStopIsNotOvertakenByTheScansRetune() {
        val inRetune = CountDownLatch(1)
        fake.answers["setHwFrequency"] = { inRetune.countDown(); Thread.sleep(300) }
        val s = Scanner(scope)
        s.start(listOf(nfm(a)), true, 10f, 500, host)
        assertTrue(inRetune.await(5, TimeUnit.SECONDS))
        s.stop()
        Thread.sleep(600)
        assertEquals("stopped", events.last())
        assertEquals(1, events.count { it == "stopped" })
        assertEquals(1, fake.count("setHwFrequency"))
    }

    /** The scanner's skip table: once [armed], its next clear() runs [onClear] right after it (the moment a stop releases the skipped channels). */
    private class ClearHook(val onClear: () -> Unit) : java.util.concurrent.ConcurrentHashMap<Long, SkipState>() {
        @Volatile var armed: Thread? = null
        override fun clear() {
            super.clear()
            if (Thread.currentThread() === armed) { armed = null; onClear() }
        }
    }

    /**
     * A stop while a channel is skipped: the scan never tunes that channel again. The stop used to
     * release the skipped channels before it stopped the scan, and the scan, still running, then
     * looked at the skipped channel once more. The test lets the scan run on at that moment.
     */
    @Test fun aStopDoesNotLetTheScanTuneASkippedChannel() {
        val tuned = java.util.concurrent.atomic.AtomicLong()
        fake.answers["setHwFrequency"] = { args -> tuned.set(args[0] as Long) }
        // a line only in the window of [a]: its check fails, so it is skipped; [b]'s window is empty
        val atB = CountDownLatch(1)
        val go = CountDownLatch(1)
        val hold = java.util.concurrent.atomic.AtomicBoolean(false)
        fake.answers["peekSpectrum"] = { args ->
            val out = args[0] as FloatArray
            val n = out.size
            val line = if (tuned.get() == planned(a)) ((a - planned(a)) / (rate.toDouble() / n) + n / 2).toInt() else -100
            for (i in out.indices) out[i] = if (kotlin.math.abs(i - line) <= 3) -60f else -100f
            // the scan measures [b]'s window: it waits there until the stop has released the skipped channels
            if (tuned.get() == planned(b) && hold.getAndSet(false)) { atB.countDown(); go.await(5, TimeUnit.SECONDS) }
            ++frame
        }
        val s = Scanner(scope)
        val mark = java.util.concurrent.atomic.AtomicInteger(-1)
        val hook = ClearHook {
            go.countDown()
            // the scan has the time to look at the next window (or has ended)
            waitFor(2_000) { tunedSince(mark.get(), a) || !s.state.value.running }
        }
        Scanner::class.java.getDeclaredField("skips").apply { isAccessible = true }.set(s, hook)
        s.start(listOf(nfm(a), nfm(b)), true, 10f, 500, host, never(fails = 1))
        assertTrue("skipped", waitFor(10_000) { s.state.value.skipped == setOf(a) })
        hold.set(true)
        assertTrue("at b", atB.await(5, TimeUnit.SECONDS))
        mark.set(fake.calls.size)
        hook.armed = Thread.currentThread()
        s.stop()
        assertTrue(waitFor(2_000) { !s.state.value.running })
        assertFalse("the skipped channel was tuned after the stop", tunedSince(mark.get(), a))
    }

    /** Whether the scan tuned to [ch] (its window or the channel itself) in a call after the first [from]. */
    private fun tunedSince(from: Int, ch: Long) = from >= 0 && synchronized(fake.calls) {
        fake.calls.drop(from).any { (it.name == "setHwFrequency" && it.args[0] == planned(ch)) || (it.name == "analogTune" && it.args[0] == ch) }
    }

    /** "Scannen" twice: the end of the first scan is not written over the second. */
    @Test fun aSecondStartIsNotMarkedStoppedByTheFirst() {
        val slowMs = java.util.concurrent.atomic.AtomicLong(150)
        val spectrum = fake.answers.getValue("peekSpectrum")
        fake.answers["peekSpectrum"] = { args -> Thread.sleep(slowMs.get()); spectrum(args) }
        lines = emptyList()
        val s = Scanner(scope)
        s.start(listOf(nfm(a)), true, 10f, 500, host)
        assertTrue(waitFor(5_000) { fake.count("peekSpectrum") > 0 })
        s.start(listOf(nfm(a), nfm(b)), true, 10f, 500, host)
        slowMs.set(0)
        Thread.sleep(600)  // the first scan has ended by now
        assertTrue(s.running)
        assertTrue("shown as running", s.state.value.running)
        assertFalse("status of the first scan's end", s.state.value.status == tr("Gestoppt"))
        s.stop()
        assertTrue(waitFor(2_000) { !s.state.value.running })
    }

    /**
     * A recording that is played back keeps its own centre: the channels are measured where they
     * are in that spectrum, not where they would be at the centre the plan asked for.
     */
    @Test fun channelsAreMeasuredAtTheCentreTheStickHas() {
        val fixed = a + 200_000
        fake.answers["centerFrequency"] = { fixed }
        fake.answers["analogTune"] = { fixed }
        lines = listOf(a - fixed)
        val found = object : Scanner.Activity {
            override suspend fun verify() = true
            override fun active() = true
            override val stopOnHit get() = true
        }
        val s = Scanner(scope)
        // the second channel is not in the recording at all
        s.start(listOf(nfm(a), nfm(a + 5_000_000)), true, 10f, 500, host, found)
        assertTrue("found", waitFor(5_000) { s.state.value.hits.any { it.freq == a } })
        assertTrue(waitFor(2_000) { !s.running })
        assertEquals("centres told to the host", setOf(fixed), centers.toSet())
        assertEquals(listOf<Any?>(a), synchronized(fake.calls) { fake.calls.filter { it.name == "analogTune" }.map { it.args[0] } }.distinct())
    }

    /** A range scan that cannot start says why; a range of more than 20,000 channels is no longer cut without a word. */
    @Test fun rangeScanSaysWhyItCannotStart() {
        fun check(start: Long?, end: Long?, step: Int) = app.pocketspectra.ui.rangeScanProblem(start, end, step)
        assertNull(check(144_000_000, 146_000_000, 12_500))
        assertEquals(tr("In MHz eingeben, z. B. 430,000."), check(null, 146_000_000, 12_500))
        assertEquals(tr("Ende muss über dem Anfang liegen."), check(146_000_000, 146_000_000, 12_500))
        assertEquals(tr("Ende muss über dem Anfang liegen."), check(146_000_000, 144_000_000, 12_500))
        assertNull(check(100_000_000, 200_000_000, 5_000))  // 20,000 steps
        assertEquals(tr("Höchstens {0} Kanäle: Bereich kleiner oder Raster gröber.", MAX_RANGE_CHANNELS), check(100_000_000, 200_005_000, 5_000))
        assertEquals(20_001, Radio.rangeChannels(100_000_000, 200_000_000, 5_000, Demod.NFM, 12_500).size)
    }

    /** [Scanner.signal]: true while the channel listened to carries its signal, false in the hang time and after the scan. */
    @Test fun signalFollowsWhatIsHeard() {
        val s = Scanner(scope)
        assertFalse(s.signal)
        s.start(listOf(nfm(a)), false, 10f, 5_000, host)
        // the moment the signal is up, the channel it is on is shown
        assertTrue("heard", spinFor(5_000) { s.signal })
        assertEquals(a, s.state.value.current?.freq)
        lines = emptyList()  // the transmission ends; the scanner stays for the hang time
        assertTrue("quiet", waitFor(2_000) { !s.signal })
        assertEquals(a, s.state.value.current?.freq)
        lines = listOf(a - planned(a))
        assertTrue("heard again", waitFor(2_000) { s.signal })
        s.stop()
        assertTrue(waitFor(2_000) { !s.signal })
    }
}
