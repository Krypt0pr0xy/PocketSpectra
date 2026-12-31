// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.os.Looper
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.data.Demod
import app.pocketspectra.ui.squelchGainHint
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/**
 * The squelch against the stick's gain (issue #55). The engine refers the level to 30 dB of gain
 * from every Engine.setGain (host tests dsp and engine); here is the app's side, against
 * [FakeEngine]: the slider's value reaches the engine unchanged at every gain, each gain change
 * reaches the engine, the meter shows the level the squelch compares, and where the gain is not
 * known (the tuner's AGC, direct sampling) the line under the slider says that the threshold then
 * follows the stick's gain.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class SquelchGainTest {
    private val fake = FakeEngine()
    private var engineBefore: EngineApi? = null
    private var settingsBefore: Settings? = null
    private var squelchBefore = 0f
    private var voiceBefore = 0f

    companion object {
        private var ready = false
    }

    private fun set(name: String, value: Any?) {
        val f = Radio.javaClass.getDeclaredField(name).apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<Any?>).value = value
    }

    private fun idle() = shadowOf(Looper.getMainLooper()).idle()

    /** Every value the engine's squelch was given since the last [FakeEngine.clear]. */
    private fun squelches() = synchronized(fake.calls) { fake.calls.filter { it.name == "setSquelch" }.map { it.args[0] as Float } }

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        if (!ready) { Radio.init(ApplicationProvider.getApplicationContext()); ready = true }
        set("_device", DeviceState.Connected("fake", listOf(0, 100, 200, 300, 400)))
        settingsBefore = Radio.settings.value
        squelchBefore = Radio.analog.value.squelch
        voiceBefore = Radio.voiceSquelch.value
        Radio.setDemod(Demod.NFM)
        fake.clear()
    }

    @After fun tearDown() {
        Radio.stop(); idle()
        Radio.setSquelch(squelchBefore)
        Radio.setVoiceSquelch(voiceBefore)
        settingsBefore?.let { b -> Radio.updateSettings { b } }
        listOf("signalDb", "squelchLevelDb").forEach { fake.answers.remove(it) }
        engineBefore?.let { Engine.impl = it }
    }

    /** A fixed gain moved by 10 dB down and up: each value reaches the engine, the threshold the app sends stays the slider's. */
    @Test fun aGainChangeReachesTheEngineAndTheThresholdStays() {
        Radio.updateSettings { it.copy(gain = 300, directSampling = false) }
        Radio.startRadio(); idle()
        Radio.setSquelch(-60f)
        assertEquals(300, fake.last("setGain"))
        assertEquals(-60f, fake.last("setSquelch"))
        assertFalse("a fixed gain is known", Radio.squelchFollowsGain.value)
        for (g in listOf(200, 400)) {
            fake.clear()
            Radio.updateSettings { it.copy(gain = g) }
            assertEquals("the new gain reaches the engine", g, fake.last("setGain"))
            assertTrue("the app does not move the threshold: ${squelches()}", squelches().all { it == -60f })
            assertFalse(Radio.squelchFollowsGain.value)
        }
        assertNull("no line under the slider", squelchGainHint(Radio.squelchFollowsGain.value, Radio.analog.value.squelch))
        // digital voice: its own value, the same engine squelch
        Radio.startDigitalVoice(); idle()
        Radio.setVoiceSquelch(-55f)
        fake.clear()
        Radio.updateSettings { it.copy(gain = 200) }
        assertEquals(200, fake.last("setGain"))
        assertTrue("digital voice: ${squelches()}", squelches().all { it == -55f })
    }

    /** The tuner's AGC («Stick») and direct sampling: the gain is not known, the line under a squelch that is on says so. */
    @Test fun theLineSaysWhenTheGainIsNotKnown() {
        Radio.updateSettings { it.copy(gain = Engine.GAIN_AUTO, gainMode = GainMode.STICK, directSampling = false) }
        Radio.startRadio(); idle()
        assertEquals(Engine.GAIN_AUTO, fake.last("setGain"))
        assertTrue("the tuner's AGC", Radio.squelchFollowsGain.value)
        assertNotNull("a squelch that is on", squelchGainHint(Radio.squelchFollowsGain.value, -60f))
        assertNull("«Aus»", squelchGainHint(Radio.squelchFollowsGain.value, -100f))
        Radio.updateSettings { it.copy(gainMode = GainMode.APP) }
        assertTrue("the app's control sets a step", fake.last("setGain") != Engine.GAIN_AUTO)
        assertFalse("the app's control: known", Radio.squelchFollowsGain.value)
        Radio.updateSettings { it.copy(gain = 300) }
        assertFalse("a fixed gain: known", Radio.squelchFollowsGain.value)
        // the fake engine's centre is 0: below 24 MHz, direct sampling is in the signal path
        Radio.updateSettings { it.copy(directSampling = true) }
        assertTrue("direct sampling", Radio.squelchFollowsGain.value)
        assertNotNull(squelchGainHint(Radio.squelchFollowsGain.value, -60f))
        Radio.updateSettings { it.copy(directSampling = false) }
        assertFalse(Radio.squelchFollowsGain.value)
        assertNull(squelchGainHint(false, -60f))
    }

    /** «Aus» reaches the engine as -200 (open at every gain), in the radio, in WFM and in digital voice. */
    @Test fun offIsOpenAtEveryGain() {
        Radio.updateSettings { it.copy(gain = 400) }
        Radio.startRadio(); idle()
        Radio.setSquelch(-100f)
        assertEquals(-200f, fake.last("setSquelch"))
        Radio.setSquelch(-70f)
        assertEquals(-70f, fake.last("setSquelch"))
        Radio.setDemod(Demod.WFM)
        Radio.setSquelch(-100f)
        assertEquals("WFM", -200f, fake.last("setSquelch"))
        Radio.setDemod(Demod.NFM)
        Radio.startDigitalVoice(); idle()
        Radio.setVoiceSquelch(-100f)
        assertEquals("digital voice", -200f, fake.last("setSquelch"))
    }

    /** A HackRF's «tuner AGC» is a fixed 36 dB, and it has no direct sampling: its gain stays known. */
    @Test fun aHackRfKeepsItsGainKnown() {
        set("_device", DeviceState.Connected("HackRF One", listOf(0, 200, 400, 600), hackRf = true))
        // below 24 MHz with the switch on: on an RTL stick no tuner gain, on a HackRF the same gain
        Radio.updateSettings { it.copy(gain = Engine.GAIN_AUTO, directSampling = true) }
        Radio.startRadio(); idle()
        assertEquals(Engine.GAIN_AUTO, fake.last("setGain"))
        assertFalse("HackRF: its AGC setting and the direct sampling switch leave the gain known", Radio.squelchFollowsGain.value)
        set("_device", DeviceState.Connected("fake", listOf(0, 100, 200, 300, 400)))
        Radio.updateSettings { it.copy(gain = 300) }
        assertTrue("an RTL stick in direct sampling", Radio.squelchFollowsGain.value)
    }

    /** The meter and its threshold mark use the level the squelch compares, not the raw channel level. */
    @Test fun theMeterShowsTheLevelTheSquelchCompares() {
        assertEquals("without one, the squelch level is the level", -42f, SignalState(-42f).squelchDb)
        fake.answers["signalDb"] = { -70f }
        fake.answers["squelchLevelDb"] = { -60f }
        Radio.startRadio(); idle()
        val end = System.currentTimeMillis() + 5_000
        while (Radio.signal.value.squelchDb != -60f && System.currentTimeMillis() < end) Thread.sleep(20)
        assertEquals(-60f, Radio.signal.value.squelchDb)
        assertEquals("the raw level stays for its other readers", -70f, Radio.signal.value.db)
    }
}
