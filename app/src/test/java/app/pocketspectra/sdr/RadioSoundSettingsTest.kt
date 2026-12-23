// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.media.AudioManager
import android.os.Looper
import androidx.test.core.app.ApplicationProvider
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/**
 * Sound and settings against the fake engine: a settings write does not undo what the audio focus
 * asked for, pulled earphones end the sound, and a ppm suggestion does not outlive the correction
 * it was measured against.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class RadioSoundSettingsTest {
    private val fake = FakeEngine()
    private var engineBefore: EngineApi? = null
    private var gainBefore = 0
    private var ppmBefore = 0

    private fun idle() = shadowOf(Looper.getMainLooper()).idle()

    private fun field(name: String) = Radio.javaClass.getDeclaredField(name).apply { isAccessible = true }

    @Suppress("UNCHECKED_CAST")
    private fun flow(name: String) = field(name).get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<Any?>

    private fun holdsFocus() = field("focusRequest").get(Radio) != null

    private fun focusListener(): AudioManager.OnAudioFocusChangeListener {
        val req = field("focusRequest").get(Radio)!!
        return req.javaClass.getMethod("getOnAudioFocusChangeListener").invoke(req) as AudioManager.OnAudioFocusChangeListener
    }

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        if (!ready) { Radio.init(ApplicationProvider.getApplicationContext()); ready = true }
        flow("_device").value = DeviceState.Connected("fake", listOf(0, 100))
        gainBefore = Radio.settings.value.gain
        ppmBefore = Radio.settings.value.ppm
        Radio.setPagerListen(false)
        fake.clear()
    }

    @After fun tearDown() {
        Radio.stop(); idle()
        Radio.setPagerListen(false)
        Radio.updateSettings { it.copy(gain = gainBefore, ppm = ppmBefore) }
        engineBefore?.let { Engine.impl = it }
    }

    /** A settings write during a call or under a navigation prompt keeps the radio silent or quiet. */
    @Test fun settingsWriteKeepsTheFocusVolume() {
        Radio.startRadio(); idle()
        assertEquals(1f, fake.last("setVolume"))
        for ((loss, volume) in listOf(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT to 0f, AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK to 0.2f)) {
            focusListener().onAudioFocusChange(loss)
            assertEquals(volume, fake.last("setVolume"))
            fake.clear()
            Radio.updateSettings { it.copy(gain = if (it.gain == 100) 0 else 100) }
            assertEquals("volume written with the settings", 1, fake.count("setVolume"))
            assertEquals("back to full volume by a settings write", volume, fake.last("setVolume"))
            focusListener().onAudioFocusChange(AudioManager.AUDIOFOCUS_GAIN)
            assertEquals(1f, fake.last("setVolume"))
            Radio.updateSettings { it.copy(gain = if (it.gain == 100) 0 else 100) }
            assertEquals(1f, fake.last("setVolume"))
        }
        // after a stop nothing of the loss is left for the next settings write
        focusListener().onAudioFocusChange(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT)
        Radio.stop(); idle()
        Radio.updateSettings { it.copy(gain = if (it.gain == 100) 0 else 100) }
        assertEquals(1f, fake.last("setVolume"))
    }

    /** Earphones pulled: what is listened to stops. */
    @Test fun pulledEarphonesStopTheRadio() {
        Radio.startRadio(); idle()
        assertEquals(Function.RADIO, Radio.function.value)
        Radio.soundRouteLost(); idle()
        assertEquals(Function.IDLE, Radio.function.value)
    }

    /** Earphones pulled: a data function with "listen" on keeps receiving, silent, also through a settings write. */
    @Test fun pulledEarphonesSilenceAListeningDecoder() {
        Radio.startPager(); idle()
        Radio.setPagerListen(true)
        assertEquals(true, holdsFocus())
        fake.clear()
        Radio.soundRouteLost(); idle()
        assertEquals(Function.PAGER, Radio.function.value)
        assertEquals(0f, fake.last("setVolume"))
        assertEquals(false, holdsFocus())
        Radio.updateSettings { it.copy(gain = if (it.gain == 100) 0 else 100) }
        assertEquals(0f, fake.last("setVolume"))
        // the listen switch asks for the sound again
        Radio.setPagerListen(false)
        Radio.setPagerListen(true)
        assertEquals(true, holdsFocus())
        assertEquals(1f, fake.last("setVolume"))
    }

    /** No sound plays (a silent decoder): pulled earphones change nothing. */
    @Test fun pulledEarphonesLeaveASilentDecoderAlone() {
        Radio.startAdsb(); idle()
        fake.clear()
        Radio.soundRouteLost(); idle()
        assertEquals(Function.ADSB, Radio.function.value)
        assertEquals(0, fake.count("setVolume"))
    }

    /** A ppm suggestion was measured against one correction: a change by hand takes it away. */
    @Test fun ppmChangeForgetsTheSuggestion() {
        flow("_ppmSuggestion").value = PpmSuggestion(3, 4)
        Radio.updateSettings { it.copy(gain = if (it.gain == 100) 0 else 100) }
        assertNotNull("another setting leaves it", Radio.ppmSuggestion.value)
        Radio.updateSettings { it.copy(ppm = it.ppm + 3) }
        assertNull(Radio.ppmSuggestion.value)
        // accepting adds the difference once
        val ppm = Radio.settings.value.ppm
        flow("_ppmSuggestion").value = PpmSuggestion(2, 4)
        Radio.answerPpmSuggestion(true)
        assertEquals(ppm + 2, Radio.settings.value.ppm)
        assertNull(Radio.ppmSuggestion.value)
    }

    companion object {
        private var ready = false
    }
}
