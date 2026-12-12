// SPDX-License-Identifier: GPL-2.0-or-later
package android.util

object Log {
    @JvmStatic fun d(tag: String, msg: String): Int = 0
    @JvmStatic fun i(tag: String, msg: String): Int { System.err.println("I $tag: $msg"); return 0 }
    @JvmStatic fun w(tag: String, msg: String): Int { System.err.println("W $tag: $msg"); return 0 }
    @JvmStatic fun w(tag: String, msg: String, t: Throwable?): Int = w(tag, msg + (t?.let { ": $it" } ?: ""))
    @JvmStatic fun e(tag: String, msg: String): Int { System.err.println("E $tag: $msg"); return 0 }
    @JvmStatic fun e(tag: String, msg: String, t: Throwable?): Int = e(tag, msg + (t?.let { ": $it" } ?: ""))
    @JvmStatic fun getStackTraceString(t: Throwable?): String = t?.stackTraceToString() ?: ""
}
