// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.os.Looper
import androidx.test.core.app.ApplicationProvider
import kotlinx.coroutines.async
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import kotlin.math.abs
import kotlin.random.Random

/**
 * The retune check through [Radio.checkLine] against the fake engine: the stick moves and comes
 * back, the audio is muted and the tuner filter as wide as the rate only while it runs, the radio
 * is tuned where it was afterwards, and nothing moves when the check cannot run.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class RetuneCheckRadioTest {
    private val fake = FakeEngine()
    private var engineBefore: EngineApi? = null
    private val rnd = Random(7)

    /** The fake stick: its centre, and what it shows there (absolute Hz, dB over the floor). */
    private var centre = 0L
    private var onAir = listOf<Pair<Double, Double>>()
    private var tiedToCentre = listOf<Pair<Double, Double>>()
    private val rate = 1_920_000
    private var dwell = 0

    private fun idle() = shadowOf(Looper.getMainLooper()).idle()

    private fun set(owner: Any, name: String, value: Any?) {
        val f = owner.javaClass.getDeclaredField(name).apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(owner) as kotlinx.coroutines.flow.MutableStateFlow<Any?>).value = value
    }

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        if (!ready) { Radio.init(ApplicationProvider.getApplicationContext()); ready = true }
        set(Radio, "_device", DeviceState.Connected("fake", listOf(0, 100)))
        fake.answers["sampleRate"] = { rate }
        fake.answers["centerFrequency"] = { centre }
        fake.answers["setHwFrequency"] = { a -> centre = a[0] as Long; null }
        // the radio's own rule, roughly: the station 150 kHz to 668 kHz from the centre, else 300 kHz beside it
        fake.answers["analogTune"] = { a ->
            val f = a[0] as Long
            if (abs(f - centre) !in 150_000L..668_000L) centre = f - 300_000
            centre
        }
        fake.answers["searchSpectrumBegin"] = { ++dwell }
        fake.answers["searchSpectrumRead"] = { a ->
            val lines = onAir.map { SynthLine(it.first, it.second) } + tiedToCentre.map { SynthLine(centre + it.first, it.second) }
            val (m, x) = syntheticLook(centre, rate, lines, rnd)
            m.copyInto(a[1] as FloatArray)
            x.copyInto(a[2] as FloatArray)
            1
        }
        Radio.startRadio(); idle()
        Radio.tune(430_000_000L); idle()
        fake.clear()
    }

    @After fun tearDown() {
        Radio.stop(); idle()
        engineBefore?.let { Engine.impl = it }
    }

    /** Runs [Radio.checkLine] off the main thread while this (the main) thread runs the main looper. */
    private fun check(hz: Double): RetuneResult {
        val job = Radio.scope.async { Radio.checkLine(hz) }
        val until = System.currentTimeMillis() + 20_000
        while (!job.isCompleted && System.currentTimeMillis() < until) { idle(); Thread.sleep(2) }
        idle()
        assertTrue("check finished", job.isCompleted)
        @OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
        return job.getCompleted()
    }

    private fun whole() = fake.calls.filter { it.name == "setTunerFilterWhole" }.map { it.args[0] }
    private fun muted() = fake.calls.filter { it.name == "setAudioMuted" }.map { it.args[0] }

    @Test fun lineOfTheReceiverMovesAndTheRadioComesBack() {
        val before = centre
        tiedToCentre = listOf(-250_000.0 to 22.0)   // 429.45 MHz with the centre at 429.7 MHz
        assertTrue(Radio.lineCheckPossible())
        val r = check(before - 250_000.0)
        assertEquals(r.describe(), RetuneVerdict.MOVED, r.verdict)
        assertEquals(3, fake.count("searchSpectrumBegin"))
        // there and back: the second look half a band away, the stick where it was afterwards
        val hops = fake.calls.filter { it.name == "setHwFrequency" }.map { it.args[0] as Long }
        assertTrue("$hops", hops.size >= 2 && abs(hops[0] - before) > 900_000)
        assertEquals(before, centre)
        assertEquals(430_000_000L, fake.last("analogTune"))
        assertEquals(Radio.analog.value.center, before)
        // muted and the whole band only while it ran
        assertEquals(listOf(true, false), muted())
        // (the poll loop also writes the filter's state: whole before the first hop, narrow again at the end)
        val firstHop = fake.calls.indexOfFirst { it.name == "setHwFrequency" }
        assertEquals(true, fake.calls.take(firstHop).lastOrNull { it.name == "setTunerFilterWhole" }?.args?.get(0))
        assertEquals(false, whole().last())
        assertEquals(false, Radio.lineChecking.value)
    }

    @Test fun signalOnTheAirStays() {
        onAir = listOf(430_212_500.0 to 25.0)
        val r = check(430_212_500.0)
        assertEquals(r.describe(), RetuneVerdict.STAYS, r.verdict)
        assertEquals(2, fake.count("searchSpectrumBegin"))
        assertEquals(430_212_500.0, r.lineHz, 300.0)
        assertTrue(abs(r.shiftHz) > 800_000)
    }

    @Test fun notWhereTheCheckCannotRun() {
        onAir = listOf(430_212_500.0 to 25.0)
        // another function
        Radio.startPager(); idle()
        fake.clear()
        assertEquals(false, Radio.lineCheckPossible())
        assertEquals(RetuneVerdict.NOT_MEASURED, check(430_212_500.0).verdict)
        assertEquals(0, fake.count("setHwFrequency"))
        assertEquals(0, fake.count("searchSpectrumBegin"))
        // the radio's narrow input (240 kS/s)
        Radio.startRadio(); idle()
        fake.answers["sampleRate"] = { 240_000 }
        fake.clear()
        assertEquals(RetuneVerdict.NOT_MEASURED, check(430_212_500.0).verdict)
        assertEquals(0, fake.count("setHwFrequency"))
        assertEquals(0, fake.count("setAudioMuted"))
    }

    companion object {
        private var ready = false
    }
}
