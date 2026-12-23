// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import androidx.test.core.app.ApplicationProvider
import java.io.File
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** Meteor LRPT: the symbol files of meteor_demod (up to 400 MB each) do not pile up. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class LrptRunnerTest {
    /** A meteor_demod stand-in that only records its arguments. */
    private class FakeTool : ToolProcess(ApplicationProvider.getApplicationContext(), "meteor_demod") {
        var args: List<String> = emptyList()
        override fun makeFifo(name: String) = "/cache/$name"
        override fun start(args: List<String>, cwd: File, onStdout: (String) -> Unit, onStderr: (String) -> Unit, onExit: (String?) -> Unit): String? {
            this.args = args
            return null
        }
        override fun stop() {}
        /** The file given with -o. */
        val out: File get() = File(args[args.indexOf("-o") + 1])
    }

    @Test fun symbolFilesOfEarlierPassesGo() {
        val ctx = ApplicationProvider.getApplicationContext<Context>()
        val before = Engine.impl
        Engine.impl = FakeEngine().api
        try {
            val scope = CoroutineScope(Dispatchers.Unconfined)
            val tool = FakeTool()
            val r = LrptRunner(ctx, scope, AptRunner(ctx, scope), demod = tool)
            val dir = File(ctx.filesDir, "lrpt")
            // left by a pass that could not be decoded and by one the app ended in
            val old = listOf(File(dir, "20260101-120000.s"), File(dir, "20260101-120000.bmp"), File(dir, "20260102-120000.s"))
            old.forEach { it.writeText("x") }
            r.start("Meteor-M N2-4", 72000, false)
            assertTrue("files of earlier passes", old.none { it.exists() })
            // a pass thrown away (the next one started, or reception left without a picture)
            val first = tool.out
            first.writeText("x")
            r.stop(decode = false)
            assertFalse("symbol file of a pass thrown away", first.exists())
            assertEquals(0, dir.listFiles()!!.size)
        } finally {
            Engine.impl = before
        }
    }
}
