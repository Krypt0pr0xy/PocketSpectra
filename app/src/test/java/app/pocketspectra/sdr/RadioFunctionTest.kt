// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod
import android.media.AudioManager
import android.os.Looper
import androidx.test.core.app.ApplicationProvider
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.lang.reflect.Proxy

/**
 * Function starts and stops against a fake engine ([FakeEngine]): what one function sets (mute,
 * AFC, Morse decoder, volume) must not be left for the next one, and what the user chose must
 * survive a settings change. Table-driven over all functions that start without a device.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class RadioFunctionTest {
    private val fake = FakeEngine()

    private fun set(owner: Any, name: String, value: Any?) {
        val f = owner.javaClass.getDeclaredField(name).apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(owner) as kotlinx.coroutines.flow.MutableStateFlow<Any?>).value = value
    }

    private fun idle() = shadowOf(Looper.getMainLooper()).idle()

    /** Every function that starts on the JVM, with its start. */
    private val starts: Map<Function, () -> Unit> = mapOf(
        Function.RADIO to { Radio.startRadio() }, Function.DCF77 to { Radio.startDcf77() }, Function.PAGER to { Radio.startPager() },
        Function.SSTV to { Radio.startSstv() }, Function.FAX to { Radio.startFax() }, Function.RTTY to { Radio.startRtty() },
        Function.FT8 to { Radio.startFt8() }, Function.APRS to { Radio.startAprs() }, Function.SONDE to { Radio.startSonde() },
        Function.VDL2 to { Radio.startVdl2() }, Function.TETRA to { Radio.startTetra() }, Function.DIGIVOICE to { Radio.startDigitalVoice() },
        Function.AIS to { Radio.startAis() }, Function.ACARS to { Radio.startAcars() }, Function.ISM to { Radio.startIsm() },
        Function.ADSB to { Radio.startAdsb() }, Function.TETRAPOL to { Radio.startTetrapol() },
        Function.P25 to { Radio.startP25() },
    )

    private fun start(f: Function) { starts.getValue(f)(); idle(); assertEquals(f, Radio.function.value) }

    /** The engine before the test: given back afterwards, so later test classes do not run on a fake that records forever. */
    private var engineBefore: EngineApi? = null

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        if (!ready) { Radio.init(ApplicationProvider.getApplicationContext()); ready = true }
        set(Radio, "_device", DeviceState.Connected("fake", listOf(0, 100)))
        Radio.setAfc(false)
        Radio.setCwDecode(false)
        Radio.setPagerListen(false)
        fake.clear()
    }

    @After fun tearDown() {
        Radio.stop(); idle()
        engineBefore?.let { Engine.impl = it }
    }

    /**
     * Gain "Automatisch": each function runs under the app's own control with a fixed tuner step
     * (never the tuner's AGC); back to idle the tuner's AGC returns; a manual gain is kept as it is;
     * direct sampling leaves the tuner's AGC on.
     */
    @Test fun autoGainControlsEveryFunction() {
        Radio.updateSettings { it.copy(gain = -1) }
        for (f in starts.keys) {
            start(f)
            val g = fake.last("setGain") as Int
            assert(g == 0 || g == 100) { "$f: gain $g" }
            assertEquals(AutoGain.profileFor(f)!!.name, Radio.autoGainProfile.value)
            assertNotEquals(null, Radio.autoGainDb.value)
            Radio.stop(); idle()
            assertEquals("$f: tuner AGC after stop", -1, fake.last("setGain"))
            assertEquals(null, Radio.autoGainDb.value)
        }
        Radio.updateSettings { it.copy(gain = 100) }
        start(Function.ADSB)
        assertEquals(100, fake.last("setGain"))
        assertEquals(null, Radio.autoGainDb.value)
        Radio.stop(); idle()
        Radio.updateSettings { it.copy(gain = -1, directSampling = true) }
        start(Function.FT8)
        assertEquals(-1, fake.last("setGain"))
        Radio.stop(); idle()
        Radio.updateSettings { it.copy(directSampling = false) }
    }

    /** Every function starts and stops cleanly; stopping leaves the receiver unmuted. */
    @Test fun everyFunctionStartsAndStops() {
        for (f in starts.keys) {
            start(f)
            Radio.stop(); idle()
            assertEquals(Function.IDLE, Radio.function.value)
            assertNotEquals("$f left the receiver muted", true, fake.last("setAudioMuted"))
        }
    }

    /** After any function, the radio plays: not muted, full volume, the user's AFC, no Morse decoder unless chosen. */
    @Test fun nothingIsLeftForTheRadio() {
        for (f in starts.keys) {
            start(f)
            Radio.stop(); idle()
            fake.clear()
            start(Function.RADIO)
            val muted = fake.last("setAudioMuted")
            assertNotEquals("$f -> RADIO: muted", true, muted)
            assertEquals("$f -> RADIO: AFC", false, fake.last("setAfc"))
            assertEquals("$f -> RADIO: Morse decoder", false, fake.last("setCwDecoder"))
            Radio.stop(); idle()
        }
    }

    /** The pager's listen switch only acts on the pager. */
    @Test fun pagerListenSwitchDoesNotMuteTheRadio() {
        start(Function.RADIO)
        fake.clear()
        Radio.setPagerListen(true)
        Radio.setPagerListen(false)
        assertNotEquals("radio muted by the pager switch", true, fake.last("setAudioMuted"))
        Radio.stop(); idle()
        start(Function.PAGER)
        Radio.setPagerListen(true)
        assertEquals(false, fake.last("setAudioMuted"))
        Radio.setPagerListen(false)
        assertEquals(true, fake.last("setAudioMuted"))
    }

    /** A settings change (gain, ppm …) keeps the AFC the function set, whatever the radio's switch says. */
    @Test fun settingsChangeKeepsTheAfcOfTheFunction() {
        Radio.setAfc(true)
        val expected = mapOf(Function.DCF77 to false, Function.VDL2 to false, Function.TETRA to false, Function.TETRAPOL to false, Function.P25 to false, Function.SONDE to true, Function.RADIO to true)
        for ((f, afc) in expected) {
            start(f)
            Radio.updateSettings { it.copy(gain = it.gain) }
            idle()
            assertEquals("$f: AFC after a settings change", afc, fake.last("setAfc"))
            Radio.stop(); idle()
        }
        Radio.setAfc(false)
    }

    /** The Morse decoder is off while DCF77 uses the CW receiver, and on again back in the radio. */
    @Test fun morseDecoderOffUnderDcf77() {
        Radio.setCwDecode(true)
        start(Function.RADIO)
        assertEquals(true, fake.last("setCwDecoder"))
        start(Function.DCF77)
        assertEquals(false, fake.last("setCwDecoder"))
        start(Function.RADIO)
        assertEquals(true, fake.last("setCwDecoder"))
        Radio.setCwDecode(false)
    }

    /** A call silences the radio; after a stop during the call the next start is audible again. */
    @Test fun volumeComesBackAfterATransientFocusLoss() {
        start(Function.RADIO)
        // the listener of the request the radio holds (what Android calls on a phone call)
        val req = Radio.javaClass.getDeclaredField("focusRequest").apply { isAccessible = true }.get(Radio)!!
        val listener = req.javaClass.getMethod("getOnAudioFocusChangeListener").invoke(req) as AudioManager.OnAudioFocusChangeListener
        listener.onAudioFocusChange(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT)
        assertEquals(0f, fake.last("setVolume"))
        Radio.stop(); idle()
        start(Function.RADIO)
        assertEquals("silent after the call", 1f, fake.last("setVolume"))
    }

    private fun focusListener(): AudioManager.OnAudioFocusChangeListener {
        val req = Radio.javaClass.getDeclaredField("focusRequest").apply { isAccessible = true }.get(Radio)!!
        return req.javaClass.getMethod("getOnAudioFocusChangeListener").invoke(req) as AudioManager.OnAudioFocusChangeListener
    }

    /** The AudioManager the radio uses (from the application of the first test). */
    private val audio get() = shadowOf(Radio.javaClass.getDeclaredField("audioManager").apply { isAccessible = true }.get(Radio) as AudioManager)

    /** A function started during a call stays silent until the call is over, and is audible then. */
    @Test fun startDuringACallStaysSilent() {
        start(Function.RADIO)
        focusListener().onAudioFocusChange(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT)
        Radio.stop(); idle()
        try {
            audio.setNextFocusRequestResponse(AudioManager.AUDIOFOCUS_REQUEST_DELAYED)
            fake.clear()
            start(Function.RADIO)
            assertEquals("audible during the call", 0f, fake.last("setVolume"))
            focusListener().onAudioFocusChange(AudioManager.AUDIOFOCUS_GAIN)
            assertEquals(1f, fake.last("setVolume"))
            Radio.stop(); idle()
            // refused: the volume is not turned up
            audio.setNextFocusRequestResponse(AudioManager.AUDIOFOCUS_REQUEST_FAILED)
            Radio.startDcf77(); idle()
            fake.clear()
            Radio.setDcf77Listen(true)
            assertNotEquals("volume turned up without the focus", 1f, fake.last("setVolume"))
        } finally {
            audio.setNextFocusRequestResponse(AudioManager.AUDIOFOCUS_REQUEST_GRANTED)
            Radio.setDcf77Listen(false)
        }
    }

    /** Another app takes the sound for good: a listening data function goes silent and asks again later. */
    @Test fun permanentLossSilencesADataFunction() {
        start(Function.PAGER)
        Radio.setPagerListen(true)
        try {
            assertEquals(true, holdsFocus())
            fake.clear()
            focusListener().onAudioFocusChange(AudioManager.AUDIOFOCUS_LOSS)
            pump(200)
            assertEquals(Function.PAGER, Radio.function.value)
            assertEquals("still playing over the other app", 0f, fake.last("setVolume"))
            assertEquals("focus not asked for again", false, holdsFocus())
            Radio.setPagerListen(false)
            Radio.setPagerListen(true)
            assertEquals(true, holdsFocus())
            assertEquals(1f, fake.last("setVolume"))
        } finally { Radio.setPagerListen(false) }
    }

    /** A notification refresh from a background thread (RDS, DAB) that lands after the service ended posts nothing. */
    @Test fun noNotificationAfterTheServiceEnded() {
        val ctx = ApplicationProvider.getApplicationContext<android.content.Context>()
        val running = app.pocketspectra.RadioService::class.java.getDeclaredField("running").apply { isAccessible = true }
        val nm = shadowOf(ctx.getSystemService(android.app.NotificationManager::class.java))
        running.setBoolean(null, true)
        try {
            val t = Thread { app.pocketspectra.RadioService.refresh(ctx) }
            t.start(); t.join()
            // onDestroy on the main thread before the refresh got there
            running.setBoolean(null, false)
            idle()
            assertEquals("notification after the service ended", 0, nm.allNotifications.size)
        } finally { running.setBoolean(null, false) }
    }

    /** Runs the main looper for [ms] while background jobs work. */
    private fun pump(ms: Long) {
        val end = System.currentTimeMillis() + ms
        while (System.currentTimeMillis() < end) { idle(); Thread.sleep(10) }
    }

    /**
     * Stop during a slow connect, then connect again: the new attempt waits for the cancelled one,
     * which closes what it opened; the two never open at the same time, and the new connection
     * stays open.
     */
    @Test fun cancelledConnectDoesNotCrossTheNextOne() {
        set(Radio, "_source", SourceConfig(true, "10.0.0.2", 1234))
        set(Radio, "_device", DeviceState.NoDevice)
        val inFlight = java.util.concurrent.atomic.AtomicInteger()
        var overlap = false
        var first = true
        fake.answers["openTcp"] = {
            if (inFlight.incrementAndGet() > 1) overlap = true
            if (first) { first = false; Thread.sleep(900) }
            inFlight.decrementAndGet()
            5
        }
        try {
            Radio.connect()
            pump(400)  // the first attempt is inside its (slow) open
            Radio.stop()
            Radio.connect()
            pump(2_500)
            val calls = synchronized(fake.calls) { fake.calls.map { it.name }.filter { it == "openTcp" || it == "close" } }
            assertEquals(false, overlap)
            assertEquals(2, calls.count { it == "openTcp" })
            val old = calls.indexOf("openTcp")
            assertEquals("the cancelled attempt left its connection open: $calls", true, calls.subList(old, calls.lastIndexOf("openTcp")).contains("close"))
            assertEquals("openTcp", calls.last())
            assertEquals(true, Radio.device.value is DeviceState.Connected)
        } finally {
            fake.answers.remove("openTcp")
            set(Radio, "_source", SourceConfig(false, "", 1234))
        }
    }

    /**
     * Stop after the connection is open but before the main thread has taken it over: the
     * connection is closed again, not left open (the server would stay busy for others).
     */
    @Test fun stopRightAfterTheOpenClosesTheConnection() {
        set(Radio, "_source", SourceConfig(true, "10.0.0.2", 1234))
        set(Radio, "_device", DeviceState.NoDevice)
        val inOpen = java.util.concurrent.atomic.AtomicBoolean(false)
        fake.answers["openTcp"] = { inOpen.set(true); Thread.sleep(200); 5 }
        try {
            fake.clear()
            Radio.connect()
            val end = System.currentTimeMillis() + 3_000
            while (!inOpen.get() && System.currentTimeMillis() < end) { idle(); Thread.sleep(5) }
            assertEquals(true, inOpen.get())
            // the open returns and the hand-over to the main thread is queued, not yet run
            Thread.sleep(500)
            Radio.stop()
            pump(500)
            val calls = synchronized(fake.calls) { fake.calls.map { it.name }.filter { it == "openTcp" || it == "close" } }
            assertEquals("connection left open: $calls", "close", calls.last())
            assertEquals(false, Radio.device.value is DeviceState.Connected)
        } finally {
            fake.answers.remove("openTcp")
            set(Radio, "_source", SourceConfig(false, "", 1234))
        }
    }

    /** Stopping a scan while its coroutine is about to mute: the radio must end up unmuted. */
    @Test fun scanStopIsNotFollowedByALateMute() {
        start(Function.RADIO)
        val release = java.util.concurrent.CountDownLatch(1)
        val inMute = java.util.concurrent.CountDownLatch(1)
        fake.answers["setAudioMuted"] = { a ->
            if (a[0] == true && Looper.myLooper() != Looper.getMainLooper()) { inMute.countDown(); release.await(2, java.util.concurrent.TimeUnit.SECONDS) }
            Unit
        }
        try {
            Radio.startScan(listOf(ScanChannel(145_500_000, app.pocketspectra.data.Demod.NFM, 12_500, "A"), ScanChannel(145_600_000, app.pocketspectra.data.Demod.NFM, 12_500, "B")))
            assertEquals(true, inMute.await(2, java.util.concurrent.TimeUnit.SECONDS))
            Thread { Thread.sleep(300); release.countDown() }.start()
            Radio.stopScan()
            pump(500)
            assertEquals("radio muted after the scan was stopped", false, fake.last("setAudioMuted"))
        } finally { fake.answers.remove("setAudioMuted"); release.countDown() }
    }

    /** Leaving TETRA while its carrier search is in a step: nothing of the search acts on the next function. */
    @Test fun tetraSearchStopsWithTheFunction() {
        start(Function.TETRA)
        val inStep = java.util.concurrent.CountDownLatch(1)
        fake.answers["analogTune"] = { a ->
            if (Looper.myLooper() != Looper.getMainLooper()) { inStep.countDown(); Thread.sleep(300) }
            a[0]
        }
        try {
            Radio.searchTetra(Radio.tetraFreq.value + 1_000_000)
            pump(100)
            inStep.await(1, java.util.concurrent.TimeUnit.SECONDS)
            start(Function.RADIO)
            fake.clear()
            pump(1_000)
            assertEquals("TETRA decoder started after leaving TETRA", 0, fake.count("setTetraDecoder").let { n -> if (fake.last("setTetraDecoder") == true) n else 0 })
            assertEquals("retuned by the search after leaving TETRA", 0, fake.count("analogTune"))
        } finally { fake.answers.remove("analogTune") }
    }

    /** Leaving Tetrapol while its carrier search is in a step: the search neither retunes nor starts its decoder again. */
    @Test fun tetrapolSearchStopsWithTheFunction() {
        start(Function.TETRAPOL)
        val inStep = java.util.concurrent.CountDownLatch(1)
        fake.answers["analogTune"] = { a ->
            if (Looper.myLooper() != Looper.getMainLooper()) { inStep.countDown(); Thread.sleep(300) }
            a[0]
        }
        try {
            Radio.searchTetrapol(Radio.tetrapolFreq.value, Radio.tetrapolFreq.value + 1_000_000)
            pump(100)
            inStep.await(1, java.util.concurrent.TimeUnit.SECONDS)
            start(Function.RADIO)
            fake.clear()
            pump(1_000)
            assertEquals("Tetrapol decoder started after leaving Tetrapol", 0, fake.count("setTetrapolDecoder").let { n -> if (fake.last("setTetrapolDecoder") == true) n else 0 })
            assertEquals("retuned by the search after leaving Tetrapol", 0, fake.count("analogTune"))
            assertEquals(false, Radio.tetrapolSearching.value)
        } finally { fake.answers.remove("analogTune") }
    }

    /** Leaving P25 while its carrier search is in a step: the search neither retunes nor starts its decoder again. */
    @Test fun p25SearchStopsWithTheFunction() {
        start(Function.P25)
        val inStep = java.util.concurrent.CountDownLatch(1)
        fake.answers["analogTune"] = { a ->
            if (Looper.myLooper() != Looper.getMainLooper()) { inStep.countDown(); Thread.sleep(300) }
            a[0]
        }
        try {
            Radio.searchP25(Radio.p25Freq.value, Radio.p25Freq.value + 1_000_000)
            pump(100)
            inStep.await(1, java.util.concurrent.TimeUnit.SECONDS)
            start(Function.RADIO)
            fake.clear()
            pump(1_000)
            assertEquals("P25 decoder started after leaving P25", 0, fake.count("setP25Decoder").let { n -> if (fake.last("setP25Decoder") == true) n else 0 })
            assertEquals("retuned by the search after leaving P25", 0, fake.count("analogTune"))
            assertEquals(false, Radio.p25Searching.value)
        } finally { fake.answers.remove("analogTune") }
    }

    private fun stickOpened() { Radio.javaClass.getDeclaredMethod("onOpened").apply { isAccessible = true }.invoke(Radio); idle() }

    /** A DAB station started before the stick was there plays once the stick is open. */
    @Test fun dabStartWaitsForTheStick() {
        set(Radio, "_device", DeviceState.NoDevice)
        Radio.dabPlay(app.pocketspectra.data.DabStation(0xD3A2, "SWR3", "SWR BW S", "8D", 128))
        idle()
        assertEquals(Function.IDLE, Radio.function.value)
        stickOpened()
        assertEquals(Function.DAB, Radio.function.value)
    }

    /** A start called off with "Stop" does not start when the stick comes later. */
    @Test fun stoppedStartDoesNotComeBackWithTheStick() {
        set(Radio, "_device", DeviceState.NoDevice)
        Radio.startRadio()
        idle()
        Radio.stop()
        stickOpened()
        assertEquals(Function.IDLE, Radio.function.value)
    }

    private fun holdsFocus() = Radio.javaClass.getDeclaredField("focusRequest").apply { isAccessible = true }.get(Radio) != null

    /** Audio focus follows what plays: voice mode changes and the listen switches of the data functions. */
    @Test fun focusFollowsWhatPlays() {
        Radio.setVoiceMode(VoiceMode.DSTAR)
        start(Function.DIGIVOICE)
        assertEquals("D-STAR is silent", false, holdsFocus())
        Radio.setVoiceMode(VoiceMode.DMR)
        assertEquals("DMR speaks", true, holdsFocus())
        Radio.stop(); idle()
        start(Function.PAGER)
        assertEquals(false, holdsFocus())
        Radio.setPagerListen(true)
        assertEquals("listening to the pager", true, holdsFocus())
        Radio.setPagerListen(false)
        assertEquals(false, holdsFocus())
    }

    /** playsSound follows the function, the voice mode and the listen switches (what a media service type must follow). */
    @Test fun playsSoundFollowsWhatPlays() {
        start(Function.PAGER)
        assertEquals(false, Radio.playsSound.value)
        Radio.setPagerListen(true)
        assertEquals(true, Radio.playsSound.value)
        Radio.setPagerListen(false)
        assertEquals(false, Radio.playsSound.value)
        Radio.stop(); idle()
        Radio.setVoiceMode(VoiceMode.DMR)
        start(Function.DIGIVOICE)
        assertEquals(true, Radio.playsSound.value)
        Radio.setVoiceMode(VoiceMode.DSTAR)
        assertEquals(false, Radio.playsSound.value)
        Radio.setVoiceMode(VoiceMode.DMR)
        Radio.stop(); idle()
        assertEquals(false, Radio.playsSound.value)
        start(Function.RADIO)
        assertEquals(true, Radio.playsSound.value)
    }

    /** A satellite pass that is already over is not started (it would be stopped right behind its start). */
    @Test fun passThatIsOverDoesNotStart() {
        Radio.startWx(137_100_000, "NOAA 19", true, System.currentTimeMillis() - 1_000)
        idle()
        assertEquals(Function.IDLE, Radio.function.value)
        Radio.startLrpt(137_900_000, "METEOR-M2 3", System.currentTimeMillis() - 1_000)
        idle()
        assertEquals(Function.IDLE, Radio.function.value)
    }

    /** One failing poll round (a decoder throws) does not end the decoder's loop. */
    @Test fun failingPollRoundDoesNotEndTheLoop() {
        var thrown = false
        fake.answers["tetraPoll"] = { if (!thrown) { thrown = true; throw IllegalStateException("bad record") }; ByteArray(0) }
        try {
            start(Function.TETRA)
            pump(1_300)
            assertEquals(true, fake.count("tetraPoll") >= 2)
        } finally { fake.answers.remove("tetraPoll") }
    }

    /** The same for the Tetrapol network display: a failing round does not end its loop. */
    @Test fun failingTetrapolPollRoundDoesNotEndTheLoop() {
        var thrown = false
        fake.answers["tetrapolPoll"] = { if (!thrown) { thrown = true; throw IllegalStateException("bad record") }; ByteArray(0) }
        try {
            start(Function.TETRAPOL)
            pump(1_300)
            assertEquals(true, fake.count("tetrapolPoll") >= 2)
        } finally { fake.answers.remove("tetrapolPoll") }
    }

    /** The same for the P25 network display. */
    @Test fun failingP25PollRoundDoesNotEndTheLoop() {
        var thrown = false
        fake.answers["p25Poll"] = { if (!thrown) { thrown = true; throw IllegalStateException("bad record") }; ByteArray(0) }
        try {
            start(Function.P25)
            pump(1_300)
            assertEquals(true, fake.count("p25Poll") >= 2)
        } finally { fake.answers.remove("p25Poll") }
    }

    /**
     * "Fokus": the radio takes the narrow input (240 kS/s) in every mode but WFM, the pager too; the
     * tuner filter is narrowed whatever the switch says; a scan runs on the whole band and goes back
     * to the narrow input when it ends; "Spektrum" gives the whole band back.
     */
    @Test fun focusNarrowsInputAndTunerFilter() {
        fake.answers["sampleRate"] = { if (fake.last("setAnalogNarrow") == true) 240_000 else 1_920_000 }
        val before = Radio.settings.value.tunerFilter
        try {
            Radio.updateSettings { it.copy(tunerFilter = false) }
            Radio.setDemod(Demod.NFM)
            start(Function.RADIO)
            assertEquals(false, fake.last("setAnalogNarrow"))
            Radio.setFocus(true)
            assertEquals(true, fake.last("setAnalogNarrow"))
            assertEquals(true, fake.last("setTunerFilter"))
            assertEquals(240_000, Radio.analog.value.sampleRate)
            Radio.setDemod(Demod.WFM)
            assertEquals("WFM keeps the full input", false, fake.last("setAnalogNarrow"))
            Radio.setDemod(Demod.AM)
            assertEquals(true, fake.last("setAnalogNarrow"))
            Radio.startScan(listOf(ScanChannel(145_500_000, Demod.NFM, 12_500), ScanChannel(145_600_000, Demod.NFM, 12_500)))
            assertEquals("the scan sees the whole band", false, fake.last("setAnalogNarrow"))
            assertEquals("the tuner filter too", true, fake.last("setTunerFilterWhole"))
            Radio.stopScan(); idle()
            assertEquals("back to the narrow input after the scan", true, fake.last("setAnalogNarrow"))
            Radio.stop(); idle()
            start(Function.PAGER)
            assertEquals(true, fake.last("setAnalogNarrow"))
            Radio.setFocus(false)
            assertEquals(false, fake.last("setAnalogNarrow"))
            assertEquals(false, fake.last("setTunerFilter"))
        } finally {
            Radio.setFocus(false)
            Radio.updateSettings { it.copy(tunerFilter = before) }
            fake.answers.remove("sampleRate")
        }
    }

    /**
     * Tuner filter: the switch reaches the engine; the poll loop shows what the engine set and
     * restarts the gain measurement when the width changes (not while it stays); every scanner has
     * the whole band set before it starts, and gives it back when stopped.
     */
    @Test fun tunerFilterFollowsTheSettingTheScannersAndTheGainControl() {
        var width = 900_000
        fake.answers["tunerFilter"] = { intArrayOf(1, width) }
        fake.answers["sampleRate"] = { 1_920_000 }
        try {
            Radio.updateSettings { it.copy(tunerFilter = false) }
            assertEquals(false, fake.last("setTunerFilter"))
            Radio.updateSettings { it.copy(tunerFilter = true, gain = -1) }
            assertEquals(true, fake.last("setTunerFilter"))
            start(Function.RADIO)
            pump(400)
            assertEquals(TunerFilter(1, 900_000), Radio.tunerFilter.value)
            assertEquals(false, fake.last("setTunerFilterWhole"))
            val restarts = Radio.autoGainFilterRestarts
            pump(400)
            assertEquals("width unchanged: no restart", restarts, Radio.autoGainFilterRestarts)
            width = 1_950_000
            pump(400)
            assertEquals("width changed: the gain is measured anew", restarts + 1, Radio.autoGainFilterRestarts)
            // each scanner: whole band before its first call into the engine
            for ((what, startScan, stopScan) in listOf(
                Triple("scanner", { Radio.startScan(listOf(ScanChannel(145_000_000, app.pocketspectra.data.Demod.NFM, 12_500), ScanChannel(145_025_000, app.pocketspectra.data.Demod.NFM, 12_500))) }, { Radio.stopScan() }),
                Triple("sonde search", { Radio.startSondeScan() }, { Radio.stopSondeScan() }),
                Triple("voice search", { Radio.startVoiceScan(Radio.voiceBands().first()) }, { Radio.stopVoiceScan() }),
            )) {
                fake.clear()
                startScan()
                val recorded = synchronized(fake.calls) { fake.calls.toList() }
                val calls = recorded.map { it.name }
                val whole = recorded.indexOfFirst { it.name == "setTunerFilterWhole" && it.args.first() == true }
                assert(whole >= 0) { "$what: whole band not set ($calls)" }
                val first = calls.indexOfFirst { it == "setHwFrequency" || it == "peekSpectrum" }
                assert(first < 0 || whole < first) { "$what: whole band only after $first ($calls)" }
                stopScan(); idle()
                pump(300)
                assertEquals("$what: narrow again after the scan", false, fake.last("setTunerFilterWhole"))
            }
            Radio.stop(); idle()
            assertEquals(null, Radio.tunerFilter.value)
        } finally {
            listOf("tunerFilter", "sampleRate").forEach { fake.answers.remove(it) }
            Radio.stop(); idle()
        }
    }

    /**
     * The TETRA, Tetrapol and P25 searches hop across the band: the whole band is set before their
     * first hop and taken back when they end (no write per hop). A scan ended by stopping the
     * function gives the band back before the next function's mode is set.
     */
    @Test fun searchesHaveTheWholeBandAndGiveItBack() {
        fun wholeBefore(first: String): Boolean {
            val recorded = synchronized(fake.calls) { fake.calls.toList() }
            val w = recorded.indexOfFirst { it.name == "setTunerFilterWhole" && it.args.first() == true }
            val f = recorded.indexOfFirst { it.name == first }
            return w >= 0 && (f < 0 || w < f)
        }
        for ((what, startIt, search) in listOf<Triple<String, () -> Unit, () -> Unit>>(
            Triple("TETRA", { Radio.startTetra() }, { Radio.searchTetra(392_500_000) }),
            Triple("Tetrapol", { Radio.startTetrapol() }, { Radio.searchTetrapol(380_000_000, 381_000_000) }),
            Triple("P25", { Radio.startP25() }, { Radio.searchP25(851_000_000, 852_000_000) }),
        )) {
            startIt(); idle()
            fake.clear()
            search()
            pump(100)  // the first hop
            assert(fake.count("analogTune") > 0 && wholeBefore("analogTune")) { "$what: whole band not set before the first hop" }
            Radio.stop(); idle()
            val calls = synchronized(fake.calls) { fake.calls.map { it.name to it.args.firstOrNull() } }
            val off = calls.indexOfLast { it.first == "setTunerFilterWhole" && it.second == false }
            val mode = calls.indexOfLast { it.first == "setMode" }
            assert(off >= 0 && off < mode) { "$what: whole band not given back before the next mode ($calls)" }
        }
        // a scan ended by stopping the radio
        fake.answers["sampleRate"] = { 1_920_000 }
        try {
            Radio.startScan(listOf(ScanChannel(145_000_000, app.pocketspectra.data.Demod.NFM, 12_500), ScanChannel(145_025_000, app.pocketspectra.data.Demod.NFM, 12_500)))
            fake.clear()
            Radio.stop()
            assertEquals("scan stopped with the function: band given back at once", false, fake.last("setTunerFilterWhole"))
            idle()
        } finally { fake.answers.remove("sampleRate") }
    }

    /**
     * The searches' temporary skips: the sonde search needs three failed checks (its check takes
     * 3.5 s and a sonde just after launch may not decode yet), the channel search two; a new voice
     * mode checks every channel again (no DMR sync may well be dPMR or M17).
     */
    @Test fun searchSkipsFollowTheSearch() {
        val f = Radio.javaClass.getDeclaredField("sondeActivity").apply { isAccessible = true }
        assertEquals(3, (f.get(Radio) as Scanner.Activity).failsToSkip)
        set(Radio.voiceScanner, "_state", ScanState(skipped = setOf(446_006_250L)))
        val other = VoiceMode.entries.first { it != Radio.voiceMode.value }
        val before = Radio.voiceMode.value
        Radio.setVoiceMode(other)
        assertEquals(emptySet<Long>(), Radio.voiceScanner.state.value.skipped)
        Radio.setVoiceMode(before)
    }

    /** The status line under the switch says what is true for every state. */
    @Test fun tunerFilterTexts() {
        val narrow = app.pocketspectra.ui.tunerFilterText(TunerFilter(1, 900_000))!!
        val auto = app.pocketspectra.ui.tunerFilterText(TunerFilter(0, 1_950_000))!!
        assert(narrow.contains("0,90") && narrow.contains("eng") && narrow.contains("gedämpft")) { narrow }
        assert(auto.contains("1,95") && auto.contains("automatisch")) { auto }
        for (st in listOf(-1, -2, -3, -4, -6)) assertNotEquals(null, app.pocketspectra.ui.tunerFilterText(TunerFilter(st, 0)))
        assertEquals(null, app.pocketspectra.ui.tunerFilterText(TunerFilter(-5, 0)))
        assert(!app.pocketspectra.ui.tunerFilterText(TunerFilter(-6, 0))!!.contains("MHz")) { "unknown width shown as a width" }
    }

    /**
     * The SNR of AIS, ACARS, 433 MHz and LRPT from the spectrum: with a narrowed tuner filter the
     * noise floor comes from inside it (outside, the filter has lowered the noise), and the DC
     * spike in the centre bins is no signal.
     */
    @Test fun spectrumSnrStaysInsideTheTunerFilter() {
        var id = 0
        var dc = false
        fake.answers["peekSpectrum"] = { a ->
            val out = a[0] as FloatArray
            val n = out.size
            for (i in out.indices) {
                val fromCentre = kotlin.math.abs(i - n / 2) * 960_000.0 / n
                out[i] = if (fromCentre < 175_000) -100f else -140f  // a 350 kHz filter at 0.96 MS/s
            }
            out[n / 2 + 100] = -60f        // a signal 40 dB over the noise inside the filter
            if (dc) out[n / 2] = -20f      // the DC spike, far over everything
            ++id
        }
        fake.answers["sampleRate"] = { 960_000 }
        fake.answers["tunerFilter"] = { intArrayOf(1, 350_000) }
        try {
            start(Function.ACARS)
            pump(500)
            assertEquals(40f, Radio.snr.value)
            dc = true
            pump(3_300)  // the held value of the last frames runs out
            assertEquals("the DC spike is no signal", 40f, Radio.snr.value)
        } finally { listOf("peekSpectrum", "sampleRate", "tunerFilter").forEach { fake.answers.remove(it) } }
    }

    /** An 8.33 kHz step stored by an older version (8330 Hz) is read as the grid step of the menu. */
    @Test fun storedOldAirBandStepIsTheGridStep() {
        val prefs = app.pocketspectra.data.Prefs(ApplicationProvider.getApplicationContext())
        val before = prefs.step
        try {
            prefs.step = 8_330
            assertEquals(app.pocketspectra.ui.STEPS.single { it in 8_000..8_500 }, prefs.step)
        } finally { prefs.step = before }
    }

    /** The 8.33 kHz step of the step menu stays on the air band's channel grid. */
    @Test fun airBandStepStaysOnTheGrid() {
        val step = app.pocketspectra.ui.STEPS.single { it in 8_000..8_500 }
        Radio.tune(118_000_000)
        repeat(3) { Radio.tuneBy(step.toLong()) }
        assertEquals(118_025_000L, Radio.analog.value.freq)
    }

    /** The ± buttons of RTTY and TETRA cannot take the frequency below zero (DWD long wave 147.3 kHz). */
    @Test fun frequencyButtonsStayInRange() {
        Radio.setRtty(Radio.rttySettings.value.copy(freq = 147_300 - 1_000_000))
        assertEquals(MIN_FREQ_HZ, Radio.rttySettings.value.freq)
        Radio.setTetraFreq(-25_000)
        assertEquals(MIN_FREQ_HZ, Radio.tetraFreq.value)
        Radio.setTetraFreq(392_500_000)
    }

    companion object { private var ready = false }
}

/**
 * Stands in for the native engine ([Engine.impl]) on the JVM: records every call with its
 * arguments (in the order the calls return) and answers with zeros (arrays of eight zeros, empty byte arrays and strings).
 * [last] gives the value the engine was last set to, e.g. last("setAudioMuted").
 */
class FakeEngine {
    data class Call(val name: String, val args: List<Any?>)

    val calls = java.util.Collections.synchronizedList(mutableListOf<Call>())
    /** Answers for single functions, e.g. answers["openTcp"] = { 5 }. */
    val answers = mutableMapOf<String, (List<Any?>) -> Any?>()

    val api: EngineApi = Proxy.newProxyInstance(EngineApi::class.java.classLoader, arrayOf(EngineApi::class.java)) { _, m, a ->
        val args = a?.toList().orEmpty()
        // recorded when the call returns: an answer that blocks shows where it really lands
        answers[m.name]?.let { ans -> return@newProxyInstance ans(args).also { calls += Call(m.name, args) } }
        calls += Call(m.name, args)
        when (m.returnType) {
            Int::class.javaPrimitiveType -> 0
            Long::class.javaPrimitiveType -> 0L
            Float::class.javaPrimitiveType -> 0f
            Double::class.javaPrimitiveType -> 0.0
            Boolean::class.javaPrimitiveType -> false
            IntArray::class.java -> IntArray(8)
            LongArray::class.java -> LongArray(8)
            FloatArray::class.java -> FloatArray(8)
            DoubleArray::class.java -> DoubleArray(8)
            ByteArray::class.java -> ByteArray(0)
            String::class.java -> ""
            else -> null
        }
    } as EngineApi

    fun clear() = calls.clear()

    /** First argument of the last call of [name], null if it was not called. */
    fun last(name: String): Any? = synchronized(calls) { calls.lastOrNull { it.name == name }?.args?.firstOrNull() }

    fun count(name: String) = synchronized(calls) { calls.count { it.name == name } }
}
