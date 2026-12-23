// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import java.nio.file.Files
import java.util.concurrent.atomic.AtomicInteger
import kotlin.test.Test
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class TileCacheTest {
    private fun dir() = Files.createTempDirectory("tiles").toFile().apply { deleteOnExit() }

    private fun waitFor(what: String, cond: () -> Boolean) {
        val until = System.currentTimeMillis() + 5000
        while (!cond()) {
            assertTrue(System.currentTimeMillis() < until, what)
            Thread.sleep(10)
        }
    }

    @Test fun aFailedTileIsAskedForAgainAndTheMapComesBack() {
        val up = java.util.concurrent.atomic.AtomicBoolean(false)
        val asked = AtomicInteger()
        val tiles = TileCache("", dir()) { asked.incrementAndGet(); if (up.get()) ByteArray(8) else throw java.io.IOException("no route") }
        assertTrue(tiles.reachable)
        tiles.get(8, 133, 86)
        waitFor("the failed request shows") { !tiles.reachable }
        // still down: asking again changes nothing
        waitFor("second request") { tiles.retry(); asked.get() >= 2 }
        assertFalse(tiles.reachable)
        // the server answers again (the screen stays open the whole time)
        up.set(true)
        waitFor("reachable again") { tiles.retry(); tiles.reachable }
    }

    @Test fun mapScreensShareTheTwoRequestThreads() {
        val d = dir()
        repeat(6) { n -> TileCache("", d) { ByteArray(8) }.get(3, n, 1) }
        waitFor("requests ran") { d.walkTopDown().count { it.name.endsWith(".png") } == 6 }
        val threads = Thread.getAllStackTraces().keys.count { it.name == "tiles" }
        assertTrue(threads in 1..2, "$threads tile threads for six map screens")
    }
}
