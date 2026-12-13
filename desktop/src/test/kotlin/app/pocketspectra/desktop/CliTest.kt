// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull

class CliTest {
    @Test
    fun frequencies() {
        assertEquals(147_325_000L, Cli.parseFreq("147.325M"))
        assertEquals(433_920_000L, Cli.parseFreq("433.92m"))
        assertEquals(145_800_000L, Cli.parseFreq("145800k"))
        assertEquals(1_090_000_000L, Cli.parseFreq("1.09G"))
        assertEquals(100_600_000L, Cli.parseFreq("100.6"))        // plain number below 100 000: MHz
        assertEquals(161_975_000L, Cli.parseFreq("161975000"))
        assertEquals(1_090_000_000L, Cli.parseFreq("1090MHz"))
        assertNull(Cli.parseFreq("abc"))
        assertNull(Cli.parseFreq("-5M"))
    }

    private enum class Kind { A, B }
    private data class Inner(val x: Int, val k: Kind)
    private data class Item(val name: String?, val f: Float, val list: List<Inner>, val map: Map<String, Any?>)

    @Test
    fun json() {
        assertEquals("\"a\\\"b\\nc\"", Cli.Json.str("a\"b\nc"))
        assertEquals("[1,2]", Cli.Json.of(listOf(1, 2)))
        assertEquals("null", Cli.Json.of(Float.NaN))
        // app data classes (package app.pocketspectra) become objects with their fields
        val s = Cli.Json.of(Item(null, 1.5f, listOf(Inner(3, Kind.B)), mapOf("k" to true)))
        assertEquals("{\"name\":null,\"f\":1.5,\"list\":[{\"x\":3,\"k\":\"B\"}],\"map\":{\"k\":true}}", s)
    }
}
