// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import app.pocketspectra.data.Demod
import app.pocketspectra.sdr.DeviceState
import app.pocketspectra.sdr.GainMode
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertTrue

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

    @Test
    fun autorecSteps() {
        val s = Cli.parseSteps("adsb:10,pager@466.075M:5,radio@100.6M:3")
        assertEquals(3, s.size)
        assertEquals(app.pocketspectra.sdr.RecStep(app.pocketspectra.sdr.Function.ADSB, null, null, 10), s[0])
        assertEquals(466_075_000L, s[1].freq)
        assertEquals(Demod.WFM, s[2].demod)
        assertFailsWith<Cli.CliError> { Cli.parseSteps("adsb") }
        assertFailsWith<Cli.CliError> { Cli.parseSteps("gibtsnicht:5") }
        assertFailsWith<Cli.CliError> { Cli.parseSteps("pager@abc:5") }
    }

    private fun check(vararg a: String) = Cli.check(Cli.parse(a.toList()))

    @Test
    fun optionsAreCheckedBeforeAnyIsApplied() {
        val c = check("radio", "--gain", "38.6", "--gain-control", "stick", "--server", "[::1]:1235", "--demod", "nfm", "--freq", "145.5M")
        assertEquals(386, c.gain)
        assertEquals(GainMode.STICK, c.gainMode)
        assertEquals("[::1]" to 1235, c.server)
        assertEquals(Demod.NFM, c.demod)
        assertEquals(145_500_000L, c.freq)
        assertEquals("host" to 1234, check("pager", "--server", "host").server)
        // a wrong option after --gain or --server: check() fails, so run() never applies them
        assertFailsWith<Cli.CliError> { check("pager", "--gain", "30", "--gain-control", "x") }
        assertFailsWith<Cli.CliError> { check("pager", "--server", "host", "--secs", "x") }
        assertFailsWith<Cli.CliError> { check("radio", "--gain", "auto", "--demod", "xyz") }
        assertFailsWith<Cli.CliError> { check("pager", "--server", "host", "--file", "rec.cu8", "--rate", "960000") }
        assertFailsWith<Cli.CliError> { check("fax", "--gain", "30", "--file", "rec.cu8", "--center", "1M", "--rate", "960000") }
        assertFailsWith<Cli.CliError> { check("dcf77", "--gain", "30") }
        assertFailsWith<Cli.CliError> { Cli.parse(listOf("pager", "--nope")) }
    }

    @Test
    fun functionsListsWhatRunTakes() {
        val names = Cli.runnable().map { it.name.lowercase() }
        // every listed function passes run's check; MPT1327 has a start branch and is one of them
        for (n in names) check(n)
        assertTrue("mpt1327" in names)
        assertFalse("idle" in names)
        assertFalse("dcf77" in names)
        assertFalse("wxsat" in names)
        check("mpt1327", "--freq", "170M")
    }

    @Test
    fun autorecChecksItsOptions() {
        val a = Cli.parseAutorec(listOf("adsb:10", "--server", "[::1]:1235", "--name", "Nacht"))
        assertEquals(1, a.steps.size)
        assertEquals("[::1]" to 1235, a.server)
        assertEquals("Nacht", a.name)
        val b = Cli.parseAutorec(listOf("--name", "x", "adsb:10"))
        assertNull(b.server)
        assertEquals("CLI", Cli.parseAutorec(listOf("adsb:10")).name)
        assertFailsWith<Cli.CliError> { Cli.parseAutorec(listOf("adsb:10", "--secs", "5")) }      // an option of run
        assertFailsWith<Cli.CliError> { Cli.parseAutorec(listOf("adsb:10", "--nme", "x")) }      // a typing error
        assertFailsWith<Cli.CliError> { Cli.parseAutorec(listOf("adsb:10", "--name")) }
        assertFailsWith<Cli.CliError> { Cli.parseAutorec(listOf("adsb:10", "pager:5")) }         // steps go in one word
        assertFailsWith<Cli.CliError> { Cli.parseAutorec(listOf("--name", "x")) }
    }

    @Test
    fun aRunWithoutReceptionIsAnError() {
        val gaveUp = DeviceState.Error("Server 10.0.0.9:1234 nicht erreichbar.")
        // the radio gave up the connection, also to a --server: the run ends
        assertEquals(gaveUp.message, Cli.failure(gaveUp, started = false, idle = true, elapsedMs = 20_000, ended = false))
        assertNull(Cli.failure(gaveUp, started = false, idle = true, elapsedMs = 5_000, ended = false))
        // --secs over and reception never ran: no stick, or the server not reached in time
        assertEquals("Kein Stick gefunden", Cli.failure(DeviceState.NoDevice, started = false, idle = true, elapsedMs = 10_000, ended = true))
        assertEquals(gaveUp.message, Cli.failure(gaveUp, started = false, idle = true, elapsedMs = 10_000, ended = true))
        assertEquals("Empfang nicht gestartet", Cli.failure(DeviceState.Connecting("10.0.0.9:1234"), started = false, idle = true, elapsedMs = 3_000, ended = true))
        // a headless run without --secs keeps waiting for a stick
        assertNull(Cli.failure(DeviceState.NoDevice, started = false, idle = true, elapsedMs = 60_000, ended = false))
        // a run that received ends well
        assertNull(Cli.failure(DeviceState.Connected("RTL-SDR", emptyList()), started = true, idle = false, elapsedMs = 10_000, ended = true))
    }

    @Test
    fun ctrlCWaitsUntilTheStoredSettingsAreBack() {
        var hook: Thread? = null
        var restoredAt = 0L
        val code = Cli.untilSignal(
            addHook = { hook = it },
            body = { done ->
                hook!!.start()   // Ctrl+C: the JVM runs the hooks and ends when they return
                while (!done.get()) Thread.sleep(5)
                7
            },
            restore = { Thread.sleep(600); restoredAt = System.nanoTime() },
        )
        hook!!.join()
        val hookEnded = System.nanoTime()
        assertEquals(7, code)
        assertTrue(restoredAt in 1..hookEnded)
        // and it does not wait for nothing after a normal end
        var late: Thread? = null
        Cli.untilSignal(addHook = { late = it }, body = { 0 }, restore = {})
        val t0 = System.nanoTime()
        late!!.start(); late!!.join()
        assertTrue(System.nanoTime() - t0 < 2_000_000_000L)
    }

    @Test
    fun aLongRunDoesNotCollectEveryPositionOfAShip() {
        val news = Cli.News()
        news.baseline(listOf("stored message"))
        assertEquals(emptyList<Int>(), news.fresh(listOf("stored message")))
        var printed = 0
        for (i in 1..20_000) {
            // two ships that move with every look, one that lies in port
            val keys = listOf("ship 1 at $i", "ship 2 at $i", "ship 3 in port")
            val f = news.fresh(keys)
            assertEquals(if (i == 1) listOf(0, 1, 2) else listOf(0, 1), f)
            printed += f.size
        }
        assertEquals(40_001, printed)
        assertTrue(news.size <= 4, "${news.size} keys kept")
        // the list was empty for a moment (function restarted): what was stored before the run stays known
        news.fresh(emptyList())
        assertEquals(listOf(1), news.fresh(listOf("stored message", "new message", "new message")))
        // keyed by the aircraft's address: once in the whole run, also when it was out of the list
        val once = Cli.News(forget = false)
        assertEquals(listOf(0), once.fresh(listOf("4B1234")))
        once.fresh(emptyList())
        assertEquals(listOf(1), once.fresh(listOf("4B1234", "3C6789")))
    }

    @Test
    fun anOwnCacheFolderPerRun() {
        val base = java.nio.file.Files.createTempDirectory("cache").toFile().apply { deleteOnExit() }
        java.io.File(base, "cli-111/adsb").mkdirs()          // killed run
        java.io.File(base, "cli-222").mkdirs()               // a run that still lives
        java.io.File(base, "tiles").mkdirs()                 // the window's
        val own = Cli.ownCache(base, 333) { it == 222L }
        assertEquals(java.io.File(base, "cli-333"), own)
        assertEquals(setOf("cli-222", "cli-333", "tiles"), base.list()!!.toSet())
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
