// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.app.NotificationManager
import android.content.Intent
import android.os.Looper
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.sdr.AutoRecorder
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.Engine
import app.pocketspectra.sdr.EngineApi
import app.pocketspectra.sdr.FakeEngine
import app.pocketspectra.sdr.Function
import app.pocketspectra.sdr.Radio
import app.pocketspectra.sdr.RecPlan
import app.pocketspectra.sdr.RecStart
import app.pocketspectra.sdr.RecStep
import app.pocketspectra.sdr.SourceConfig
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.android.controller.ServiceController
import org.robolectric.annotation.Config
import org.robolectric.shadows.ShadowChoreographer
import org.robolectric.shadows.ShadowPowerManager

/**
 * How the app is stopped: swiped away in the recent apps (the service's onTaskRemoved), "Stopp"
 * in the notification, and leaving it with Home (which does not stop it). Against the real
 * [Radio] and [RadioService] on a fake engine ([FakeEngine]).
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class RadioServiceStopTest {
    private val fake = FakeEngine()
    private var engineBefore: EngineApi? = null
    private val app get() = ApplicationProvider.getApplicationContext<android.app.Application>()
    private val notifications get() = shadowOf(app.getSystemService(NotificationManager::class.java)).allNotifications

    private fun idle() = shadowOf(Looper.getMainLooper()).idle()

    private fun waitFor(what: String, ms: Long = 5_000, cond: () -> Boolean) {
        val end = System.currentTimeMillis() + ms
        while (true) {
            idle()
            if (cond()) return
            if (System.currentTimeMillis() > end) fail("waited in vain: $what")
            Thread.sleep(5)
        }
    }

    private fun pump(ms: Long) { val end = System.currentTimeMillis() + ms; while (System.currentTimeMillis() < end) { idle(); Thread.sleep(5) } }

    @Suppress("UNCHECKED_CAST")
    private fun flow(name: String) = Radio.javaClass.getDeclaredField(name).apply { isAccessible = true }.get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<Any?>

    private fun serviceWanted() = Radio.javaClass.getDeclaredField("serviceWanted").apply { isAccessible = true }.getBoolean(Radio)

    /** Whether the service was stopped from outside (Radio's stopService) since the last call. */
    private fun stoppedFromOutside(): Boolean {
        var any = false
        while (shadowOf(app).nextStoppedService != null) any = true
        return any
    }

    /** The radio playing with the service in the foreground, as after a start in the app. */
    private fun receiving(): ServiceController<RadioService> {
        Radio.startRadio(); idle()
        assertEquals(Function.RADIO, Radio.function.value)
        assertTrue("no service asked for", serviceWanted())
        val service = Robolectric.buildService(RadioService::class.java).create().startCommand(0, 1)
        idle()
        assertTrue("no notification while receiving", notifications.isNotEmpty())
        assertTrue("no wake lock while receiving", ShadowPowerManager.getLatestWakeLock()?.isHeld == true)
        fake.clear()
        stoppedFromOutside()
        return service
    }

    /** The service ended as Android ends it after stopSelf(). */
    private fun assertServiceGone(service: ServiceController<RadioService>) {
        assertTrue("the service did not stop itself", shadowOf(service.get()).isStoppedBySelf)
        assertFalse("service still wanted", serviceWanted())
        service.destroy(); idle()
        assertEquals("notification left", 0, notifications.size)
        assertFalse("wake lock left", ShadowPowerManager.getLatestWakeLock()?.isHeld == true)
        assertFalse(RadioService.isRunning)
    }

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        Radio.init(app)
        flow("_device").value = DeviceState.Connected("fake", listOf(0, 100))
        Radio.screenShown = false
        AutoRecorder.tickMs = 10
        AutoRecorder.minuteMs = 300
        fake.clear()
    }

    @After fun tearDown() {
        AutoRecorder.stop()
        waitFor("the program stops") { AutoRecorder.live.value == null }
        Radio.stop(); idle()
        pump(200)  // a close or connect still under way
        Radio.screenShown = false
        flow("_source").value = SourceConfig(false, "", 1234)
        flow("_device").value = DeviceState.Connected("fake", listOf(0, 100))
        AutoRecorder.tickMs = 1_000
        AutoRecorder.minuteMs = 60_000
        engineBefore?.let { Engine.impl = it }
    }

    /** Swiped away: reception ends, the stick is closed, the service and its notification go. */
    @Test fun swipeAwayStopsAndReleasesTheStick() {
        val service = receiving()
        service.get().onTaskRemoved(Intent(app, MainActivity::class.java))
        idle()
        assertEquals(Function.IDLE, Radio.function.value)
        assertEquals("shown as connected after the release", DeviceState.NoDevice, Radio.device.value)
        waitFor("the stick is closed") { fake.count("close") > 0 }
        assertTrue("the service was not let go", stoppedFromOutside())
        assertServiceGone(service)
    }

    /** rtl_tcp: the connection is closed, and the next start of the app connects again, after that close. */
    @Test fun nextStartAfterSwipeAwayOpensAgain() {
        flow("_source").value = SourceConfig(true, "10.0.0.2", 1234)
        fake.answers["openTcp"] = { 5 }
        fake.answers["close"] = { Thread.sleep(200); null }
        try {
            val service = receiving()
            service.get().onTaskRemoved(null)
            service.destroy()
            // the app opened again at once: it waits for the close, then connects
            Radio.connectOnResume()
            waitFor("connected again") { Radio.device.value is DeviceState.Connected }
            val calls = synchronized(fake.calls) { fake.calls.map { it.name }.filter { it == "close" || it == "openTcp" } }
            assertEquals("opened before the close: $calls", "openTcp", calls.last())
            assertTrue("not closed: $calls", "close" in calls)
        } finally { listOf("openTcp", "close").forEach { fake.answers.remove(it) } }
    }

    /** Home, Back, the screen going off: the activity stops, the radio and its service go on. */
    @Test fun homeKeepsReceiving() {
        val service = receiving()
        if (!diagnostics) { Diagnostics.install(app); diagnostics = true }  // the screen asks it about the last exit
        Radio.prefs.onboardingDone = true
        // no frames: the screen's running animations would keep the main looper busy for ever
        ShadowChoreographer.setPaused(true)
        try {
            val activity = Robolectric.buildActivity(MainActivity::class.java).setup()
            assertTrue(Radio.screenShown)
            activity.pause().stop()
            pump(200)
            assertFalse(Radio.screenShown)
            activity.destroy()
        } finally { ShadowChoreographer.setPaused(false) }
        assertEquals(Function.RADIO, Radio.function.value)
        assertTrue(Radio.device.value is DeviceState.Connected)
        assertEquals("stick closed in the background", 0, fake.count("close"))
        assertFalse("the service stopped itself", shadowOf(service.get()).isStoppedBySelf)
        assertFalse("the service was stopped", stoppedFromOutside())
        assertTrue(notifications.isNotEmpty())
        service.destroy()
    }

    private fun stopFromNotification(service: ServiceController<RadioService>) {
        service.get().onStartCommand(Intent(app, RadioService::class.java).setAction("app.pocketspectra.STOP"), 0, 2)
        idle()
    }

    /** "Stopp" in the notification with the app in the background: the same full stop as swiping it away. */
    @Test fun notificationStopInTheBackgroundReleasesTheStick() {
        val service = receiving()
        stopFromNotification(service)
        assertEquals(Function.IDLE, Radio.function.value)
        assertEquals(DeviceState.NoDevice, Radio.device.value)
        waitFor("the stick is closed") { fake.count("close") > 0 }
        assertServiceGone(service)
    }

    /** "Stopp" in the notification over the open app: reception ends, the stick stays ready for the app's start buttons. */
    @Test fun notificationStopOverTheAppKeepsTheStickOpen() {
        val service = receiving()
        Radio.screenShown = true
        stopFromNotification(service)
        pump(200)
        assertEquals(Function.IDLE, Radio.function.value)
        assertTrue(Radio.device.value is DeviceState.Connected)
        assertEquals(0, fake.count("close"))
        assertServiceGone(service)
    }

    /**
     * A running Auto-Recorder program ends like a stop by hand, its report says so; an armed one
     * stays armed (its alarm starts the app anew, it does not need the process).
     */
    @Test fun swipeAwayEndsARunningProgramAndKeepsArmedOnes() {
        val armed = RecPlan(8, "Später", listOf(RecStep(Function.ADSB, minutes = 1)), start = RecStart.TIME, armed = true, at = System.currentTimeMillis() + 3_600_000)
        AutoRecorder.savePlan(armed)
        try {
            AutoRecorder.start(RecPlan(7, "Test", listOf(RecStep(Function.ADSB, minutes = 200))))
            waitFor("the step runs") { AutoRecorder.live.value?.started == true }
            val service = Robolectric.buildService(RadioService::class.java).create().startCommand(0, 1)
            idle()
            service.get().onTaskRemoved(null)
            waitFor("the program ends") { AutoRecorder.live.value == null }
            idle()
            val html = AutoRecorder.lastReport.value!!.file.readText()
            assertTrue("not ended as stopped by hand", html.contains("Von Hand gestoppt"))
            assertFalse(html.contains("Von Hand unterbrochen"))
            assertEquals(Function.IDLE, Radio.function.value)
            waitFor("the stick is closed") { fake.count("close") > 0 }
            val plan = AutoRecorder.plans.value.single { it.id == 8L }
            assertTrue("the armed program was disarmed", plan.armed)
            assertNotNull(plan.nextAt.takeIf { it > System.currentTimeMillis() })
            assertServiceGone(service)
        } finally { AutoRecorder.deletePlan(8) }
    }

    companion object {
        private var diagnostics = false
    }
}
