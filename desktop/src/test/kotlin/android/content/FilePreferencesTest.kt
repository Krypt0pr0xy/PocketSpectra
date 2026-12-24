// SPDX-License-Identifier: GPL-2.0-or-later
package android.content

import java.io.File
import java.nio.file.Files
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class FilePreferencesTest {
    private fun file() = File(Files.createTempDirectory("prefs").toFile().apply { deleteOnExit() }, "settings.properties")

    @Test fun applyOnEveryTuningStepWritesTheFileOnce() {
        val f = file()
        val p = FilePreferences(f, delayMs = 60_000)
        for (hz in 1..200) p.edit().putLong("lastFreq", 100_000_000L + hz).apply()
        // the value is there for the app at once, the file follows
        assertEquals(100_000_200L, p.getLong("lastFreq", 0))
        assertEquals(0, p.writes)
        p.flush()
        assertEquals(1, p.writes)
        assertEquals(100_000_200L, FilePreferences(f).getLong("lastFreq", 0))
        p.flush()
        assertEquals(1, p.writes, "nothing new: nothing written")
    }

    @Test fun applyReachesTheFileByItselfAfterTheDelay() {
        val f = file()
        val p = FilePreferences(f, delayMs = 50)
        p.edit().putInt("a", 1).apply()
        p.edit().putInt("a", 2).apply()
        val until = System.currentTimeMillis() + 5000
        while (p.writes == 0 && System.currentTimeMillis() < until) Thread.sleep(10)
        assertEquals(2, FilePreferences(f).getInt("a", 0))
        // a change after the write is written again
        p.edit().putInt("a", 3).apply()
        while (p.writes < 2 && System.currentTimeMillis() < until) Thread.sleep(10)
        assertEquals(3, FilePreferences(f).getInt("a", 0))
    }

    @Test fun commitWritesAtOnce() {
        val f = file()
        val p = FilePreferences(f, delayMs = 60_000)
        p.edit().putString("s", "x").putBoolean("b", true).commit()
        val q = FilePreferences(f)
        assertEquals("x", q.getString("s", null))
        assertTrue(q.getBoolean("b", false))
    }

    @Test fun aValueThatCannotBeReadGetsItsDefaultAndTheRestIsKept() {
        val f = file()
        f.writeText("gain=i:38x\nppm=i:12\nlevel=f:\nname=s:Keller\nflag=b:true\nlast=l:1e9\n")
        val p = FilePreferences(f)
        assertEquals(7, p.getInt("gain", 7))
        assertEquals(12, p.getInt("ppm", 0))
        assertEquals(1.5f, p.getFloat("level", 1.5f))
        assertEquals(5L, p.getLong("last", 5))
        assertEquals("Keller", p.getString("name", null))
        assertFalse(p.contains("gain"))
    }

    @Test fun noTemporaryFileStaysBehind() {
        val f = file()
        FilePreferences(f).edit().putInt("a", 1).commit()
        assertEquals(listOf(f.name), f.parentFile.list()!!.toList())
    }

    /** The result of the rename was ignored: commit() said true and the values counted as stored. */
    @Test fun aFileThatCannotBeReplacedIsReportedAndWrittenLater() {
        val f = file()
        val p = FilePreferences(f, delayMs = 60_000)
        // a folder with something in it where the settings file belongs: the rename fails
        f.mkdirs()
        val block = File(f, "x").apply { writeText("x") }
        assertFalse(p.edit().putInt("a", 1).commit())
        assertEquals(0, p.writes)
        assertEquals(1, p.getInt("a", 0), "the value stays for the running program")
        assertTrue(f.parentFile.listFiles()!!.none { it.name.endsWith(".tmp") }, "no temporary file left")
        block.delete(); f.delete()
        p.flush()
        assertEquals(1, p.writes)
        assertEquals(1, FilePreferences(f).getInt("a", 0))
    }
}
