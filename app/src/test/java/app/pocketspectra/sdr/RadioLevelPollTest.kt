// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import androidx.test.core.app.ApplicationProvider
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * [Radio.pollInputLevel] (developer view, the command line's status thread) takes the engine's
 * level, which empties it. It does so under the gain control's lock: between its look at "no
 * control runs" and the take, the control cannot start and lose its first reading to the poll.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class RadioLevelPollTest {
    private val fake = FakeEngine()
    private var engineBefore: EngineApi? = null

    companion object {
        private var ready = false
    }

    private fun field(name: String) = Radio.javaClass.getDeclaredField(name).apply { isAccessible = true }

    @Before fun setUp() {
        engineBefore = Engine.impl
        Engine.impl = fake.api
        if (!ready) { Radio.init(ApplicationProvider.getApplicationContext()); ready = true }
    }

    @After fun tearDown() {
        engineBefore?.let { Engine.impl = it }
    }

    @Test fun theLevelIsTakenUnderTheGainLock() {
        val lock = field("autoGainLock").get(Radio)
        val control = field("autoGain")
        val before = control.get(Radio)
        control.set(Radio, null)  // a fixed gain or the stick's AGC: the poll reads the level itself
        try {
            var held: Boolean? = null
            fake.answers["takeLevel"] = { held = Thread.holdsLock(lock); doubleArrayOf(0.0, -30.0, 1000.0) }
            Radio.pollInputLevel()
            assertEquals("takeLevel called with the gain lock held", true, held)
            assertEquals(-30.0, Radio.inputLevel.value!![1], 0.0)
        } finally {
            control.set(Radio, before)
        }
    }
}
