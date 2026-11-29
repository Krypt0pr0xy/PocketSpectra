// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** Engine records (as built by jni.cpp vdl2Poll) -> messages. */
class Vdl2RunnerTest {
    @Test fun parsesRecords() {
        val r = Vdl2Runner(CoroutineScope(Dispatchers.Unconfined))
        val us = '\u001f'
        val rs = '\u001e'
        val raw = "3C6444${us}1${us}10918A${us}4${us}I${us}1${us}D-AIRA${us}H1${us}LH1234${us}HELLO${us}-21.5$rs" +
            "10918A${us}4${us}3C6444${us}1${us}U${us}0${us}${us}${us}${us}${us}-30.0$rs"
        r.handle(raw.toByteArray(Charsets.ISO_8859_1))
        val m = r.messages.value
        assertEquals(2, m.size)
        assertEquals('U', m[0].kind)          // newest first
        val a = m[1]
        assertTrue(a.acars && a.downlink)
        assertEquals("3C6444", a.aircraft)
        assertEquals("D-AIRA", a.registration)
        assertEquals("LH1234", a.flight)
        assertEquals("HELLO", a.text)
        assertEquals("3C6444", m[0].aircraft)  // uplink: the aircraft is the destination
    }
}
