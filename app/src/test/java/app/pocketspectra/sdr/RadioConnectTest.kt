// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.os.Looper
import androidx.test.core.app.ApplicationProvider
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.GlobalScope
import kotlinx.coroutines.launch
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * Connecting and disconnecting against the fake engine: "Trennen" of the rtl_tcp connection, a
 * search asked for while the stick still connects, and the service during the factory calibration.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class RadioConnectTest {
    private val fake = FakeEngine()
    private var engineBefore: EngineApi? = null

    private fun idle() = shadowOf(Looper.getMainLooper()).idle()

    private fun field(name: String) = Radio.javaClass.getDeclaredField(name).apply { isAccessible = true }

    @Suppress("UNCHECKED_CAST")
    private fun flow(name: String) = field(name).get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<Any?>

    private fun stickOpened() { Radio.javaClass.getDeclaredMethod("onOpened").apply { isAccessible = true }.invoke(Radio); idle() }

    private fun waitFor(ms: Long, what: () -> Boolean) {
        val end = System.currentTimeMillis() + ms
        while (!what() && System.currentTimeMillis() < end) { idle(); Thread.sleep(5) }
    }

    private fun pump(ms: Long) = waitFor(ms) { false }

    /** The engine's opens and closes, in order. */
    private fun linkCalls() = synchronized(fake.calls) { fake.calls.map { it.name }.filter { it == "openTcp" || it == "close" } }

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        if (!ready) { Radio.init(ApplicationProvider.getApplicationContext()); ready = true }
        flow("_device").value = DeviceState.Connected("fake", listOf(0, 100))
        fake.clear()
    }

    @After fun tearDown() {
        Radio.stop(); idle()
        Radio.cancelFactoryCal(wait = true)
        pump(300)  // a close or connect still under way
        flow("_source").value = SourceConfig(false, "", 1234)
        flow("_device").value = DeviceState.Connected("fake", listOf(0, 100))
        engineBefore?.let { Engine.impl = it }
    }

    private fun onServer() {
        flow("_source").value = SourceConfig(true, "10.0.0.2", 1234)
        fake.answers["openTcp"] = { 5 }
    }

    /** "Trennen": not connected at once, and coming back to the app does not take the server again; "Verbinden" does. */
    @Test fun disconnectedByHandStaysDisconnectedOnResume() {
        onServer()
        Radio.disconnectNet()
        assertEquals("still counted as connected while the close is queued", DeviceState.NoDevice, Radio.device.value)
        pump(300)
        assertEquals(listOf("close"), linkCalls())
        Radio.connectOnResume()
        pump(600)
        assertEquals("the server was taken again on resume", 0, fake.count("openTcp"))
        assertEquals(DeviceState.NoDevice, Radio.device.value)
        Radio.connect()
        waitFor(3_000) { Radio.device.value is DeviceState.Connected }
        assertEquals(true, Radio.device.value is DeviceState.Connected)
        assertEquals(1, fake.count("openTcp"))
    }

    /** No stick found before (not disconnected by hand): coming back to the app looks again. */
    @Test fun resumeConnectsFromACleanState() {
        onServer()
        flow("_device").value = DeviceState.NoDevice
        Radio.connectOnResume()
        waitFor(3_000) { Radio.device.value is DeviceState.Connected }
        assertEquals(true, Radio.device.value is DeviceState.Connected)
        // after "Trennen" and a new source the flag is gone as well
        Radio.disconnectNet()
        pump(300)
        Radio.setSource(true, "10.0.0.3", 1234)
        waitFor(3_000) { Radio.device.value is DeviceState.Connected }
        assertEquals(true, Radio.device.value is DeviceState.Connected)
    }

    /** A start right after "Trennen" gets a connection of its own, opened after the old one is closed. */
    @Test fun startRightAfterDisconnectKeepsItsConnection() {
        onServer()
        fake.answers["close"] = { Thread.sleep(300); null }
        try {
            Radio.disconnectNet()
            Radio.startRadio()
            waitFor(4_000) { Radio.function.value == Function.RADIO }
            pump(500)
            assertEquals(Function.RADIO, Radio.function.value)
            assertEquals("closed under the running function: ${linkCalls()}", "openTcp", linkCalls().last())
            assertEquals(1, fake.count("openTcp"))
            assertEquals(true, Radio.device.value is DeviceState.Connected)
        } finally { fake.answers.remove("close") }
    }

    /** "Empfang und Suche starten" while the stick still connects: the search starts with the function. */
    @Test fun searchWaitsForTheStick() {
        val searches: List<Triple<Function, () -> Unit, () -> Boolean>> = listOf(
            Triple(Function.P25, { Radio.searchP25(420_000_000L, 421_000_000L) }, { Radio.p25Searching.value }),
            Triple(Function.TETRA, { Radio.searchTetra(395_000_000L, 390_000_000L) }, { Radio.tetraSearching.value }),
            Triple(Function.TETRAPOL, { Radio.searchTetrapol(380_000_000L, 381_000_000L) }, { Radio.tetrapolSearching.value }),
            Triple(Function.DIGIVOICE, { Radio.startVoiceScan(Radio.VoiceBand("Test", 446_000_000L, 446_200_000L, 12_500)) }, { Radio.voiceScanner.running }),
        )
        // a stick rate the channel scan can plan with: at 0 it ends at once, often before it is looked at
        fake.answers["sampleRate"] = { 1_920_000 }
        for ((f, search, searching) in searches) {
            flow("_device").value = DeviceState.NoDevice
            search(); idle()
            assertEquals(Function.IDLE, Radio.function.value)
            assertEquals("$f", false, searching())
            stickOpened()
            assertEquals(f, Radio.function.value)
            assertEquals("$f: reception started, the search did not", true, searching())
            Radio.stop(); idle()
            assertEquals("$f", false, searching())
            // nothing is left for the next time the stick opens
            stickOpened()
            assertEquals(Function.IDLE, Radio.function.value)
            assertEquals("$f", false, searching())
        }
    }

    /** The waiting search is called off with its start: by "Stop", and by the start of another function. */
    @Test fun waitingSearchIsCalledOff() {
        flow("_device").value = DeviceState.NoDevice
        Radio.searchP25(420_000_000L, 421_000_000L); idle()
        Radio.stop()
        stickOpened()
        assertEquals(Function.IDLE, Radio.function.value)
        assertEquals(false, Radio.p25Searching.value)

        flow("_device").value = DeviceState.NoDevice
        Radio.searchP25(420_000_000L, 421_000_000L); idle()
        Radio.startRadio(); idle()
        stickOpened()
        assertEquals(Function.RADIO, Radio.function.value)
        Radio.startP25(); idle()
        assertEquals(Function.P25, Radio.function.value)
        assertEquals("search of an earlier start", false, Radio.p25Searching.value)
    }

    /** The factory calibration takes minutes with no function running: the service (wake lock) is held for it. */
    @Test fun factoryCalibrationHoldsTheService() {
        fake.answers["info"] = { "Stick A" }
        fake.answers["calTune"] = { true }
        fake.answers["calStep"] = { 768_000.0 }
        fun wanted() = field("serviceWanted").getBoolean(Radio)
        try {
            stickOpened()
            assertEquals(false, wanted())
            Radio.startFactoryCal()
            waitFor(2_000) { fake.count("calTune") > 0 }
            assertEquals(true, Radio.factoryCalState.value.running)
            assertEquals("no service during the calibration", true, wanted())
            // "Stopp" (notification) ends it, and the service goes
            Radio.stop()
            waitFor(3_000) { !Radio.factoryCalState.value.running }
            assertEquals(false, Radio.factoryCalState.value.running)
            assertEquals(false, wanted())
            // a function that ends the run keeps its own service
            Radio.startFactoryCal()
            waitFor(2_000) { Radio.factoryCalState.value.running }
            Radio.startRadio(); idle()
            assertEquals(false, Radio.factoryCalState.value.running)
            assertEquals(true, wanted())
        } finally {
            Radio.stop(); idle()
            Radio.cancelFactoryCal(wait = true)
            Radio.deleteFactoryCal()
            listOf("info", "calTune", "calStep").forEach { fake.answers.remove(it) }
        }
    }

    /** "Stopp" right after the start, before the run got a thread: the run still ends (no "Werksabgleich" left forever). */
    @Test fun factoryCalibrationStoppedAtOnceEnds() {
        fake.answers["info"] = { "Stick A" }
        fake.answers["calTune"] = { true }
        fake.answers["calStep"] = { 768_000.0 }
        try {
            stickOpened()
            repeat(20) { i ->
                Radio.startFactoryCal()
                Radio.stop()
                waitFor(2_000) { !Radio.factoryCalState.value.running }
                assertEquals("start $i", false, Radio.factoryCalState.value.running)
                assertEquals("start $i: service", false, field("serviceWanted").getBoolean(Radio))
            }
        } finally {
            Radio.cancelFactoryCal(wait = true)
            Radio.deleteFactoryCal()
            listOf("info", "calTune", "calStep").forEach { fake.answers.remove(it) }
        }
    }

    /** "Stopp" before the run got a thread: it sets nothing up (no calibration mode, no sweep), it only ends. */
    @OptIn(kotlinx.coroutines.DelicateCoroutinesApi::class)  // GlobalScope for the busy threads
    @Test fun factoryCalibrationStoppedBeforeItRanSetsNothingUp() {
        fake.answers["info"] = { "Stick A" }
        fake.answers["calTune"] = { true }
        fake.answers["calStep"] = { 768_000.0 }
        // every thread of Dispatchers.IO busy, so the run waits in its queue until "Stopp" has come
        val threads = maxOf(64, Runtime.getRuntime().availableProcessors())
        val busy = CountDownLatch(threads)
        val release = CountDownLatch(1)
        try {
            stickOpened()
            repeat(threads) { GlobalScope.launch(Dispatchers.IO) { busy.countDown(); release.await(10, TimeUnit.SECONDS) } }
            busy.await(5, TimeUnit.SECONDS)
            fake.clear()
            Radio.startFactoryCal()
            Radio.stop()
            release.countDown()
            waitFor(2_000) { !Radio.factoryCalState.value.running }
            assertEquals(false, Radio.factoryCalState.value.running)
            assertEquals("calibration started after Stopp", 0, fake.count("calStart"))
            assertEquals("calibration mode set after Stopp", 0, synchronized(fake.calls) { fake.calls.count { it.name == "setMode" && it.args.firstOrNull() == NativeSdr.MODE_CAL } })
            assertEquals(false, field("serviceWanted").getBoolean(Radio))
        } finally {
            release.countDown()
            Radio.cancelFactoryCal(wait = true)
            Radio.deleteFactoryCal()
            listOf("info", "calTune", "calStep").forEach { fake.answers.remove(it) }
        }
    }

    /** cancelFactoryCal(wait = true) after "Stopp" waits for the run's clean-up too, as a function's start needs it. */
    @Test fun factoryCalibrationCancelWaitsAfterStop() {
        fake.answers["info"] = { "Stick A" }
        fake.answers["calTune"] = { true }
        fake.answers["calStep"] = { 768_000.0 }
        fake.answers["setMode"] = { Thread.sleep(200); null }  // the clean-up takes a while
        try {
            stickOpened()
            Radio.startFactoryCal()
            waitFor(3_000) { fake.count("calTune") > 0 }
            Radio.stop()
            Radio.cancelFactoryCal(wait = true)
            assertEquals("returned before the run ended", false, Radio.factoryCalState.value.running)
            assertEquals(false, field("serviceWanted").getBoolean(Radio))
        } finally {
            fake.answers.remove("setMode")
            Radio.cancelFactoryCal(wait = true)
            Radio.deleteFactoryCal()
            listOf("info", "calTune", "calStep").forEach { fake.answers.remove(it) }
        }
    }

    companion object {
        private var ready = false
    }
}
