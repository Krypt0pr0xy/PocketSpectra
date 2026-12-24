// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import java.nio.file.Files
import java.util.concurrent.atomic.AtomicInteger
import kotlin.test.Test
import kotlin.test.assertEquals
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

    private fun tile(root: java.io.File, name: String, bytes: Int, ageDays: Long, now: Long) =
        java.io.File(root, name).apply { parentFile.mkdirs(); writeBytes(ByteArray(bytes)); setLastModified(now - ageDays * 86_400_000) }

    @Test fun tilesNotFetchedForALongTimeAreRemoved() {
        val root = dir()
        val now = System.currentTimeMillis()
        val old = tile(root, "a/8/1/1.png", 100, 120, now)
        val recent = tile(root, "a/8/1/2.png", 100, 10, now)
        val otherServer = tile(root, "b/3/0/0.png", 100, 91, now)
        pruneTiles(root, now)
        assertFalse(old.exists())
        assertFalse(otherServer.exists())
        assertTrue(recent.exists())
    }

    @Test fun beyondTheSizeLimitTheOldestTilesGo() {
        val root = dir()
        val now = System.currentTimeMillis()
        val tiles = (1..5).map { n -> tile(root, "a/8/1/$n.png", 1000, 6L - n, now) }   // 1 is the oldest
        pruneTiles(root, now, maxBytes = 3000)
        assertEquals(listOf(false, false, true, true, true), tiles.map { it.exists() })
        pruneTiles(root, now, maxBytes = 3000)
        assertEquals(3, tiles.count { it.exists() }, "within the limit nothing more goes")
    }

    @Test fun offlineTheOldTilesStayUntilTheServerAnswers() {
        val cache = dir()
        val now = System.currentTimeMillis()
        val old = tile(java.io.File(cache, "tiles"), "a/8/1/1.png", 100, 400, now)
        val up = java.util.concurrent.atomic.AtomicBoolean(false)
        val tiles = TileCache("", cache) { if (up.get()) ByteArray(8) else throw java.io.IOException("no route") }
        tiles.get(8, 133, 86)
        waitFor("the failed request shows") { !tiles.reachable }
        Thread.sleep(100)
        assertTrue(old.exists(), "offline nothing is pruned")
        up.set(true)
        waitFor("reachable again") { tiles.retry(); tiles.reachable }
        waitFor("pruned once online") { !old.exists() }
    }
}
