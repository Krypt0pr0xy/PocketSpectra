// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import com.sun.net.httpserver.HttpServer
import java.io.File
import java.net.InetSocketAddress
import java.nio.file.Files
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import kotlin.test.AfterTest
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertTrue
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel

class OfflineMapStoreTest {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private var server: HttpServer? = null

    @AfterTest fun end() { server?.stop(0); scope.cancel() }

    private fun waitFor(what: String, cond: () -> Boolean) {
        val until = System.currentTimeMillis() + 10_000
        while (!cond()) {
            assertTrue(System.currentTimeMillis() < until, what)
            Thread.sleep(10)
        }
    }

    /**
     * "Abbrechen" and the download again while the first request has not answered yet: the first
     * one wakes up later, and used to empty the second one's file, end its job and mark it failed.
     */
    @Test fun aCancelledDownloadLeavesTheNextOneOfTheRegionAlone() {
        val map = ByteArray(300_000) { (it * 7).toByte() }
        val requests = AtomicInteger()
        val firstArrived = CountDownLatch(1)
        val secondHalfWay = CountDownLatch(1)
        val answerFirst = CountDownLatch(1)
        val finishSecond = CountDownLatch(1)
        val s = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        s.executor = Executors.newCachedThreadPool { r -> Thread(r, "map-server").apply { isDaemon = true } }
        s.createContext("/") { ex ->
            if (requests.incrementAndGet() == 1) {
                // answers only after the second download is half through
                firstArrived.countDown()
                answerFirst.await(10, TimeUnit.SECONDS)
                ex.sendResponseHeaders(200, map.size.toLong())
                runCatching { ex.responseBody.use { it.write(map) } }
            } else {
                ex.sendResponseHeaders(200, map.size.toLong())
                ex.responseBody.use { out ->
                    out.write(map, 0, map.size / 2); out.flush()
                    secondHalfWay.countDown()
                    finishSecond.await(10, TimeUnit.SECONDS)
                    out.write(map, map.size / 2, map.size - map.size / 2)
                }
            }
        }
        s.start()
        server = s
        val dir = Files.createTempDirectory("maps").toFile().apply { deleteOnExit() }
        File(dir, "old.map.part").writeText("left by an earlier run")
        val store = OfflineMapStore(dir, scope, "http://127.0.0.1:${s.address.port}/")
        assertEquals(emptyList<String>(), dir.list()!!.toList(), "a part file of an earlier run is removed")
        val r = MapRegion("test", "Test", "test.map", "Gruppe")

        assertTrue(store.download(r, wifiOnly = false))
        assertTrue(firstArrived.await(10, TimeUnit.SECONDS))
        store.cancel(r)
        assertTrue(store.download(r, wifiOnly = false))
        assertTrue(secondHalfWay.await(10, TimeUnit.SECONDS))
        // the cancelled one gets its answer now and ends; give it time to do harm
        answerFirst.countDown()
        Thread.sleep(500)
        finishSecond.countDown()

        waitFor("the second download ends") { store.downloads.value[r.id]?.failed == true || store.installed.value.isNotEmpty() }
        assertEquals(null, store.downloads.value[r.id], "no failed download")
        assertContentEquals(map, File(dir, "test.map").readBytes())
        waitFor("no part file stays") { dir.list()!!.toList() == listOf("test.map") }
    }
}
