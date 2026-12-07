// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.app.Application
import android.content.Context
import androidx.test.core.app.ApplicationProvider
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.shadow.api.Shadow
import org.robolectric.shadows.ShadowContextImpl

/**
 * USB host is not a required feature (rtl_tcp works without it). On a device without a USB service
 * getSystemService(USB_SERVICE) returns null: the app must start, find no stick and stay usable
 * with the network source.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class UsbConnectorTest {
    private val app: Application = ApplicationProvider.getApplicationContext()

    private val listener = object : UsbConnector.Listener {
        override fun onPermissionResult(granted: Boolean) {}
        override fun onDetached() {}
        override fun onAttached() {}
    }

    private fun removeUsbService() {
        Shadow.extract<ShadowContextImpl>(app.baseContext).removeSystemService(Context.USB_SERVICE)
        assertNull("test setup: the USB service must be gone", app.getSystemService(Context.USB_SERVICE))
    }

    @Test fun withUsbServiceTheStickCanBeLookedFor() {
        val usb = UsbConnector(app, listener)
        assertTrue(usb.available)
        assertNull("no stick plugged in", usb.findDevice())
    }

    @Test fun withoutUsbServiceNoStickAndNoCrash() {
        removeUsbService()
        val usb = UsbConnector(app, listener)
        assertFalse(usb.available)
        assertNull(usb.findDevice())
        assertEquals("keine", usb.describeAll())
        usb.close()
    }

    @Test fun withoutUsbServiceRadioReportsNoDevice() {
        removeUsbService()
        Radio.init(app)
        Radio.prefs.networkSource = false
        Radio.init(app)
        assertFalse("source must be USB for this check", Radio.source.value.network)
        // Radio is one object for the whole test run: start from "not connected"
        val f = Radio::class.java.getDeclaredField("_device").apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<DeviceState>).value = DeviceState.NoDevice
        assertFalse(Radio.connect())
        assertEquals(DeviceState.NoDevice, Radio.device.value)
    }
}
