// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithContentDescription
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.performClick
import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.screens.ComposeActivityRule
import app.pocketspectra.ui.PocketSpectraTheme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * The no-stick hint and the rtl_tcp search: a found server, even the one used before, is only
 * listed. Nothing connects by itself and the source the user chose (USB) stays as it is.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class, qualifiers = "w360dp-h780dp-xxhdpi")
class NetSearchTest {
    @get:Rule(order = 0) val activity = ComposeActivityRule()
    @get:Rule(order = 1) val compose = createComposeRule()

    private fun set(owner: Any, name: String, value: Any?) {
        val f = owner.javaClass.getDeclaredField(name).apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(owner) as kotlinx.coroutines.flow.MutableStateFlow<Any?>).value = value
    }

    @Before fun setUp() {
        if (!ready) {
            app.pocketspectra.Diagnostics.install(ApplicationProvider.getApplicationContext())
            Radio.init(ApplicationProvider.getApplicationContext())
            ready = true
        }
        app.pocketspectra.i18n.I18n.setForTest("de", emptyMap())
        Radio.prefs.onboardingDone = true
        Radio.prefs.lastTab = 0
        // the user once used a server, then chose USB again
        Radio.prefs.netHost = "192.168.1.20"
        Radio.prefs.netPort = 1234
        Radio.prefs.networkSource = false
        set(Radio, "_source", SourceConfig(false, "192.168.1.20", 1234))
        set(Radio, "_device", DeviceState.NoDevice)
        set(Radio, "_function", Function.IDLE)
        // the one automatic search of the process is over
        NetDiscovery.javaClass.getDeclaredField("autoDone").apply { isAccessible = true }.setBoolean(NetDiscovery, true)
    }

    /** The search panel is in the dialog behind the chip "Kein Stick" at the top. */
    private fun openNoStick() {
        compose.onAllNodesWithContentDescription("Kein Stick").onFirst().performClick()
        compose.waitForIdle()
    }

    @Test fun rememberedServerIsListedNotConnected() {
        // a search has just found the remembered server
        set(NetDiscovery, "_state", DiscoveryState(servers = listOf(FoundServer("192.168.1.20", 1234, "R828D")), lastScan = System.currentTimeMillis()))
        compose.setContent { PocketSpectraTheme { app.pocketspectra.App() } }
        compose.waitForIdle()
        compose.mainClock.advanceTimeBy(5_000)
        compose.waitForIdle()
        openNoStick()
        assertTrue("server listed", compose.onAllNodesWithText("192.168.1.20:1234", substring = true).fetchSemanticsNodes().isNotEmpty())
        assertFalse("source switched to the network", Radio.source.value.network)
        assertFalse("network source stored", Radio.prefs.networkSource)
        assertEquals(DeviceState.NoDevice, Radio.device.value)
    }

    @Test fun runningSearchShowsProgressAndCancels() {
        set(NetDiscovery, "_state", DiscoveryState(scanning = true, done = 40, total = 253))
        compose.setContent { PocketSpectraTheme { app.pocketspectra.App() } }
        compose.waitForIdle()
        openNoStick()
        assertTrue(compose.onAllNodesWithText("40 von 253", substring = true).fetchSemanticsNodes().isNotEmpty())
        compose.onAllNodesWithText("Abbrechen").onFirst().performClick()
        compose.waitForIdle()
        assertFalse(NetDiscovery.state.value.scanning)
    }

    @Test fun noSearchUnderTheIntroduction() {
        Radio.prefs.onboardingDone = false
        NetDiscovery.javaClass.getDeclaredField("autoDone").apply { isAccessible = true }.setBoolean(NetDiscovery, false)
        val before = NetDiscovery.searches
        compose.setContent { PocketSpectraTheme { app.pocketspectra.App() } }
        compose.waitForIdle()
        assertEquals("searched while the first-start dialog was open", before, NetDiscovery.searches)
    }

    /** A cancelled search's late probes and answers do not reach the next search's progress or list. */
    @Test fun cancelledSearchDoesNotWriteIntoTheNext() {
        val old = NetDiscovery.begin()
        NetDiscovery.update(old) { it.copy(total = 253, done = 10) }
        NetDiscovery.cancel()
        val now = NetDiscovery.begin()
        NetDiscovery.update(now) { it.copy(total = 253, done = 0) }
        NetDiscovery.update(old) { it.copy(done = it.done + 1, servers = listOf(FoundServer("192.168.1.9", 1234, "R820T"))) }
        NetDiscovery.update(now) { it.copy(done = it.done + 1) }
        assertEquals(1, NetDiscovery.state.value.done)
        assertEquals(emptyList<FoundServer>(), NetDiscovery.state.value.servers)
        assertTrue(NetDiscovery.state.value.scanning)
        NetDiscovery.cancel()
        assertFalse(NetDiscovery.state.value.scanning)
    }

    companion object { private var ready = false }
}
