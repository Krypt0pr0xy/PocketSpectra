// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.content.pm.ServiceInfo
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.w3c.dom.Element
import java.io.File
import javax.xml.parsers.DocumentBuilderFactory

/**
 * What the manifest promises to the stores and to the user, read from the source files:
 *   - no Android backup and no device-to-device transfer (the settings hold the last position and
 *     the server addresses, and the app says the position stays on the device)
 *   - target API 36 or higher (Google Play's minimum since 31 August 2026)
 *   - the radio service is a "connected device" service (stick on USB or rtl_tcp server), "media
 *     playback" only in addition, with the permissions and the prerequisite each type needs
 *   - USB host is not required, so devices without it can use an rtl_tcp server
 */
class ManifestTest {
    private val android = "http://schemas.android.com/apk/res/android"

    private fun xml(path: String): Element =
        DocumentBuilderFactory.newInstance().apply { isNamespaceAware = true }
            .newDocumentBuilder().parse(File(path)).documentElement

    private val manifest = xml("src/main/AndroidManifest.xml")

    private fun children(e: Element, tag: String): List<Element> {
        val nodes = e.getElementsByTagName(tag)
        return (0 until nodes.length).map { nodes.item(it) as Element }
    }

    private val application = children(manifest, "application").single()
    private val permissions = children(manifest, "uses-permission").map { it.getAttributeNS(android, "name") }.toSet()

    @Test fun noBackupNoDeviceTransfer() {
        assertEquals("allowBackup", "false", application.getAttributeNS(android, "allowBackup"))
        assertEquals("@xml/data_extraction_rules", application.getAttributeNS(android, "dataExtractionRules"))
        assertEquals("@xml/backup_rules", application.getAttributeNS(android, "fullBackupContent"))
        val domains = listOf("root", "file", "database", "sharedpref", "external",
            "device_root", "device_file", "device_database", "device_sharedpref")
        // Android 9-11
        val old = xml("src/main/res/xml/backup_rules.xml")
        assertTrue("backup_rules must not include anything", children(old, "include").isEmpty())
        assertEquals("backup_rules must exclude every domain", domains.toSet(),
            children(old, "exclude").filter { it.getAttribute("path") == "." }.map { it.getAttribute("domain") }.toSet())
        // Android 12+
        val rules = xml("src/main/res/xml/data_extraction_rules.xml")
        for (section in listOf("cloud-backup", "device-transfer")) {
            // a missing section means "everything" on Android 12+
            val s = children(rules, section).singleOrNull()
            assertTrue("$section must be there", s != null)
            assertTrue("$section must not include anything", children(s!!, "include").isEmpty())
            val excluded = children(s, "exclude").filter { it.getAttribute("path") == "." }.map { it.getAttribute("domain") }.toSet()
            assertEquals("$section must exclude every domain", domains.toSet(), excluded)
        }
    }

    @Test fun targetsApi36() {
        val gradle = File("build.gradle.kts").readText()
        val target = Regex("""targetSdk\s*=\s*(\d+)""").find(gradle)!!.groupValues[1].toInt()
        val compile = Regex("""compileSdk\s*=\s*(\d+)""").find(gradle)!!.groupValues[1].toInt()
        assertTrue("targetSdk $target: Google Play needs 36 or higher", target >= 36)
        assertTrue("compileSdk $compile below targetSdk $target", compile >= target)
    }

    @Test fun radioServiceTypes() {
        val service = children(application, "service").single { it.getAttributeNS(android, "name") == ".RadioService" }
        val types = service.getAttributeNS(android, "foregroundServiceType").split("|").toSet()
        assertEquals(setOf("connectedDevice", "mediaPlayback"), types)
        // swiping the app away calls onTaskRemoved, which stops everything and lets the stick go
        assertEquals("false", service.getAttributeNS(android, "stopWithTask"))
        assertTrue("FOREGROUND_SERVICE_CONNECTED_DEVICE", "android.permission.FOREGROUND_SERVICE_CONNECTED_DEVICE" in permissions)
        assertTrue("FOREGROUND_SERVICE_MEDIA_PLAYBACK", "android.permission.FOREGROUND_SERVICE_MEDIA_PLAYBACK" in permissions)
        // prerequisite of connectedDevice when no USB permission was granted (rtl_tcp only)
        assertTrue("CHANGE_NETWORK_STATE", "android.permission.CHANGE_NETWORK_STATE" in permissions)
        // the types the service starts with: always a connected device, media playback only with sound
        val device = ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
        val media = ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK
        assertEquals(device, RadioService.serviceTypes(sound = false))
        assertEquals(device or media, RadioService.serviceTypes(sound = true))
    }

    @Test fun usbHostNotRequired() {
        val usb = children(manifest, "uses-feature").single { it.getAttributeNS(android, "name") == "android.hardware.usb.host" }
        assertEquals("false", usb.getAttributeNS(android, "required"))
    }
}
