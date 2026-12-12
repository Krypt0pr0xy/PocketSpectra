// SPDX-License-Identifier: GPL-2.0-or-later
package android.system

object Os {
    /** Named pipe for the decoder programs. */
    fun mkfifo(path: String, mode: Int) {
        val p = ProcessBuilder("mkfifo", "-m", Integer.toOctalString(mode), path).redirectErrorStream(true).start()
        val out = p.inputStream.bufferedReader().readText()
        if (p.waitFor() != 0) throw java.io.IOException("mkfifo $path: $out")
    }
}
