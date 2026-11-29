// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * The prebuilt decoder programs in app/src/main/jniLibs (scripts/build_tools.sh):
 *  - every LOAD segment is aligned to 16 KB, otherwise they do not start on devices with 16 KB
 *    memory pages (Android 15+, required by Google Play) and ADS-B, 433 MHz, pager, APRS and
 *    LRPT stay silent,
 *  - no path of the build machine is inside (-ffile-prefix-map).
 */
class NativeLibsTest {
    private val libs = File("src/main/jniLibs").walk().filter { it.isFile && it.name.endsWith(".so") }.toList()

    @Test fun allAbisPresent() {
        for (abi in listOf("arm64-v8a", "armeabi-v7a", "x86_64"))
            for (t in listOf("rtl_433", "dump1090", "multimon", "meteor_demod", "meteor_decode"))
                assertTrue("missing $abi/lib$t.so", File("src/main/jniLibs/$abi/lib$t.so").isFile)
    }

    @Test fun loadSegmentsAligned16k() {
        for (f in libs) {
            val aligns = loadAlignments(f.readBytes())
            assertTrue("${f.path}: no LOAD segment", aligns.isNotEmpty())
            assertTrue("${f.path}: LOAD alignment ${aligns.map { "0x" + it.toString(16) }} below 16 KB (scripts/build_tools.sh)", aligns.all { it >= 16384 })
        }
    }

    @Test fun noBuildMachinePaths() {
        val path = Regex("""(/root/|/home/|/Users/|/[^\s"]*/third_party/)""")
        for (f in libs) {
            val hits = printable(f.readBytes()).filter { path.containsMatchIn(it) }
            assertTrue("${f.path}: build path ${hits.take(3)}", hits.isEmpty())
        }
    }

    /** p_align of every PT_LOAD program header (ELF32 and ELF64, little endian). */
    private fun loadAlignments(b: ByteArray): List<Long> {
        val bb = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN)
        require(b[0] == 0x7f.toByte() && b[1] == 'E'.code.toByte()) { "no ELF file" }
        val is64 = b[4].toInt() == 2
        val phoff = if (is64) bb.getLong(0x20) else bb.getInt(0x1C).toLong() and 0xffffffffL
        val phentsize = bb.getShort(if (is64) 0x36 else 0x2A).toInt()
        val phnum = bb.getShort(if (is64) 0x38 else 0x2C).toInt()
        return (0 until phnum).mapNotNull { i ->
            val o = (phoff + i.toLong() * phentsize).toInt()
            if (bb.getInt(o) != 1) null  // PT_LOAD
            else if (is64) bb.getLong(o + 0x30) else bb.getInt(o + 0x1C).toLong() and 0xffffffffL
        }
    }

    /** Runs of at least 6 printable ASCII characters, like `strings`. */
    private fun printable(b: ByteArray): List<String> {
        val out = ArrayList<String>()
        val sb = StringBuilder()
        for (x in b) {
            val c = x.toInt() and 0xff
            if (c in 0x20..0x7e) sb.append(c.toChar()) else { if (sb.length >= 6) out.add(sb.toString()); sb.setLength(0) }
        }
        if (sb.length >= 6) out.add(sb.toString())
        return out
    }
}
