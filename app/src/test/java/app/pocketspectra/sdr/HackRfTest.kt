// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.os.Looper
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.R
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.xmlpull.v1.XmlPullParser

/**
 * HackRF One and rad1o: found by their USB IDs, opened with the HackRF driver (every other device
 * with librtlsdr), and shown as a HackRF once open (it receives below 24 MHz without direct
 * sampling). The native side has its host test (tests/run_all.sh engine).
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class HackRfTest {
    private val fake = FakeEngine()
    private var engineBefore: EngineApi? = null

    private fun field(name: String) = Radio.javaClass.getDeclaredField(name).apply { isAccessible = true }

    @Suppress("UNCHECKED_CAST")
    private fun flow(name: String) = field(name).get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<Any?>

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        Radio.init(ApplicationProvider.getApplicationContext())
        fake.clear()
    }

    @After fun tearDown() {
        Radio.stop()
        shadowOf(Looper.getMainLooper()).idle()
        field("openedHackRf").setBoolean(Radio, false)
        flow("_device").value = DeviceState.Connected("fake", listOf(0, 100))
        engineBefore?.let { Engine.impl = it }
    }

    private fun filter(): Set<Pair<Int, Int>> = buildSet {
        RuntimeEnvironment.getApplication().resources.getXml(R.xml.device_filter).use { p ->
            while (p.next() != XmlPullParser.END_DOCUMENT) if (p.eventType == XmlPullParser.START_TAG && p.name == "usb-device") {
                add(p.getAttributeValue(null, "vendor-id").toInt() to p.getAttributeValue(null, "product-id").toInt())
            }
        }
    }

    @Test fun modelsByUsbId() {
        assertEquals("HackRF One", HackRf.model(0x1d50, 0x6089))
        assertEquals("rad1o", HackRf.model(0x1d50, 0xcc15))
        assertEquals("Jawbreaker", HackRf.model(0x1d50, 0x604b))
        assertNull(HackRf.model(0x1d50, 0x6088))
        assertNull("an RTL2832U stick", HackRf.model(0x0bda, 0x2838))
    }

    @Test fun deviceFilterOffersTheBoards() {
        val ids = filter()
        for (pid in listOf(0x6089, 0xcc15, 0x604b)) assertTrue("1d50:%04x".format(pid), 0x1d50 to pid in ids)
        assertTrue(0x0bda to 0x2838 in ids)
        assertEquals("every other ID is an RTL stick", 3, ids.count { (v, p) -> HackRf.model(v, p) != null })
    }

    @Test fun eachDeviceGetsItsDriver() {
        HackRf.open(0x1d50, 0xcc15, 42)
        HackRf.open(0x0bda, 0x2838, 43)
        val calls = synchronized(fake.calls) { fake.calls.filter { it.name == "open" || it.name == "openHackRf" }.map { it.name to it.args.first() } }
        assertEquals(listOf("openHackRf" to 42, "open" to 43), calls)
    }

    @Test fun shownAsHackRfOnceOpen() {
        val settings = field("_settings")
        @Suppress("UNCHECKED_CAST")
        val s = settings.get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<Settings>
        val before = s.value
        s.value = before.copy(directSampling = false)
        try {
            field("openedHackRf").setBoolean(Radio, true)
            Radio.javaClass.getDeclaredMethod("onOpened").apply { isAccessible = true }.invoke(Radio)
            assertTrue((Radio.device.value as DeviceState.Connected).hackRf)
            assertTrue("a HackRF tunes below 24 MHz itself", Radio.hfCapable)
            val agc = Radio.javaClass.getDeclaredMethod("stickAgc").apply { isAccessible = true }
            assertFalse("no AGC of its own: «Automatisch» is the app's", agc.invoke(Radio) as Boolean)
            field("openedHackRf").setBoolean(Radio, false)
            Radio.javaClass.getDeclaredMethod("onOpened").apply { isAccessible = true }.invoke(Radio)
            assertFalse((Radio.device.value as DeviceState.Connected).hackRf)
            assertFalse("an RTL stick without direct sampling (the fake's name is no V4)", Radio.hfCapable)
        } finally {
            s.value = before
        }
    }
}
