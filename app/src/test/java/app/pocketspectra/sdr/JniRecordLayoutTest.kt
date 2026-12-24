// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * The state records between jni.cpp and the Kotlin runners. jni.cpp writes them with snprintf, field
 * after field; the runners read them by position. The host tests do not compile jni.cpp and the
 * runner tests write their records by hand, so a field added, removed or moved on one side only went
 * unseen. Here the record is built from jni.cpp itself: the test reads the snprintf of each poll
 * function, gives every field a value of its own (100 + its position) and hands the record to the
 * real runner. Each C++ member must then arrive in the Kotlin property of the same name.
 *
 * A member that has no property of its name is listed with the test (a flag that decides how others
 * are read, a value shown under another name): a new field has to be named on one of the two lists.
 */
class JniRecordLayoutTest {
    private val cpp = File("src/main/cpp")
    private val jni = File(cpp, "jni.cpp").readText()

    /** One field of a record: the C++ expression written there ("c.mcc", "st.dropped[2]"), null for fixed text. */
    private data class Field(val expr: String?)

    /** The fields the [nth] snprintf of the poll function [fn] writes, in the order of the record. */
    private fun fields(fn: String, nth: Int = 0): List<Field> {
        val body = jni.substringAfter("FN($fn)(", "").substringBefore("\nJNIEXPORT")
        check(body.isNotEmpty()) { "jni.cpp has no $fn" }
        var at = -1
        repeat(nth + 1) { at = body.indexOf("snprintf(", at + 1); check(at >= 0) { "$fn: no snprintf number $nth" } }
        // the call up to its closing bracket; string literals may hold brackets
        var depth = 0
        var end = at + "snprintf".length
        var inText = false
        while (end < body.length) {
            val ch = body[end]
            if (inText) { if (ch == '\\') end++ else if (ch == '"') inText = false }
            else if (ch == '"') inText = true
            else if (ch == '(') depth++
            else if (ch == ')' && --depth == 0) break
            end++
        }
        val call = body.substring(at, end)
        val literals = Regex(""""((?:[^"\\]|\\.)*)"""").findAll(call).toList()
        val format = literals.joinToString("") { it.groupValues[1] }
        val args = splitTopLevel(call.substring(literals.last().range.last + 1)).drop(1)
        val parts = format.split("\\x1f")
        assertEquals("$fn: conversions in the format and arguments", parts.count { '%' in it }, args.size)
        var k = 0
        return parts.map { if ('%' in it) Field(args[k++]) else Field(null) }
    }

    private fun splitTopLevel(s: String): List<String> {
        val out = mutableListOf<String>()
        var depth = 0
        val cur = StringBuilder()
        for (ch in s) {
            when {
                ch == '(' || ch == '[' -> { depth++; cur.append(ch) }
                ch == ')' || ch == ']' -> { depth--; cur.append(ch) }
                ch == ',' && depth == 0 -> { out += cur.toString().trim(); cur.clear() }
                else -> cur.append(ch)
            }
        }
        out += cur.toString().trim()
        return out
    }

    /** The record with [n] of its fields: field k holds 100 + k, or [ones] puts 1 everywhere; [set] fixes single fields by expression. */
    private fun record(fields: List<Field>, n: Int = fields.size, ones: Boolean = false, set: Map<String, Int> = emptyMap(), fixed: (Int) -> String = { "" }) =
        fields.take(n).mapIndexed { k, f -> if (f.expr == null) fixed(k) else (set[f.expr] ?: if (ones) 1 else 100 + k).toString() }.joinToString("\u001f")

    private fun property(o: Any, name: String): Any? {
        val base = name.substringBefore('[')
        val getter = o.javaClass.methods.firstOrNull { it.name == "get" + base.replaceFirstChar(Char::uppercaseChar) && it.parameterCount == 0 } ?: return Missing
        val v = getter.invoke(o)
        return if ('[' in name) (v as List<*>)[name.substringAfter('[').substringBefore(']').toInt()] else v
    }

    private object Missing

    /**
     * Every field of [fields] against the property of its name in the object of its prefix
     * ([objects]: "c" to the cell, "st" to the statistics), read from a record with a value of its
     * own per field ([distinct]) and from one of ones ([ones]: the flags). [alias]: members shown
     * under another name. Returns the members without a property.
     */
    private fun verify(what: String, fields: List<Field>, distinct: Map<String, Any>, ones: Map<String, Any>, alias: Map<String, String> = emptyMap(), set: Map<String, Int> = emptyMap()): Set<String> {
        val without = mutableSetOf<String>()
        var checked = 0
        fields.forEachIndexed { k, f ->
            val expr = f.expr ?: return@forEachIndexed
            val prefix = expr.substringBefore('.')
            val name = alias[expr] ?: expr.substringAfter('.')
            val o = distinct[prefix]
            val got = if (o == null || !Regex("""\w+(\[\d+])?""").matches(name)) Missing else property(o, name)
            if (got === Missing) { without += expr; return@forEachIndexed }
            val want = set[expr] ?: (100 + k)
            when (got) {
                is Boolean -> {
                    assertEquals("$what: field $k ($expr) as a flag, record of other values", want == 1, got)
                    assertEquals("$what: field $k ($expr) as a flag, record of ones", true, property(ones.getValue(prefix), name))
                }
                is Int -> assertEquals("$what: field $k ($expr)", want, got)
                is Long -> assertEquals("$what: field $k ($expr)", want.toLong(), got)
                is Float -> assertEquals("$what: field $k ($expr)", want.toFloat(), got, 0f)
                is String -> assertEquals("$what: field $k ($expr)", want.toString(), got)
                else -> { without += expr; return@forEachIndexed }
            }
            checked++
        }
        assertTrue("$what: only $checked fields checked by name", checked >= fields.size / 2)
        return without
    }

    private fun scope() = CoroutineScope(Dispatchers.Unconfined)

    @Test fun tetra() {
        val f = fields("tetraPoll")
        fun read(raw: String) = TetraRunner(scope()).also { it.handle(raw, 1_000) }.let { mapOf("c" to it.cell.value, "st" to it.stats.value) }
        assertEquals("every member has a property of its name", emptySet<String>(), verify("tetraPoll", f, read(record(f)), read(record(f, ones = true))))
        assertEquals("a record one field short is not read", mapOf("c" to TetraCell(), "st" to TetraStats()), read(record(f, f.size - 1)))
    }

    @Test fun tetrapol() {
        val f = fields("tetrapolPoll")
        fun read(raw: String) = TetrapolRunner(scope()).also { it.handle(raw, 1_000) }.let { mapOf("c" to it.cell.value, "st" to it.stats.value) }
        assertEquals("every member has a property of its name", emptySet<String>(), verify("tetrapolPoll", f, read(record(f)), read(record(f, ones = true))))
        assertEquals("a record one field short is not read", mapOf("c" to TetrapolCell(), "st" to TetrapolStats()), read(record(f, f.size - 1)))
    }

    @Test fun p25() {
        val f = fields("p25Poll")
        fun read(raw: String) = P25Runner(scope()).also { it.handle(raw, 1_000) }.let { mapOf("s" to it.site.value, "st" to it.stats.value) }
        // the three flags that say which blocks were received: with them set, the fields of each block are shown
        val flags = mapOf("s.nsb" to 1, "s.rfssValid" to 1, "s.ssb" to 1)
        val without = verify(
            "p25Poll", f, read(record(f, set = flags)), read(record(f, ones = true)), set = flags,
            alias = mapOf("s.frequencyOf(s.nsb ? s.channel : s.rfssChannel)" to "ccHz"),
        )
        // the flags themselves, and the RFSS block's copies of system, area, channel and class (shown when the network block is missing)
        assertEquals(setOf("s.nsb", "s.rfssValid", "s.ssb", "s.rfssSysid", "s.rfssLra", "s.rfssChannel", "s.rfssSsc"), without)
        assertEquals("a record one field short is not read", mapOf("s" to P25Site(), "st" to P25Stats()), read(record(f, f.size - 1)))
        // the records behind the main one: channel plan entry and neighbour, by position
        val iden = fields("p25Poll", 1)
        val adj = fields("p25Poll", 2)
        assertEquals(listOf(null, "i", "d.kind", "d.baseHz", "d.offsetHz", "d.spacingHz", "d.bandwidthHz", "d.slots", "d.tdma"), iden.map { it.expr })
        assertEquals(listOf(null, "a.sysid", "a.rfss", "a.site", "a.lra", "a.channel", "a.ssc", "a.flags", "s.frequencyOf(a.channel)"), adj.map { it.expr })
        val r = P25Runner(scope())
        r.handle(record(f) + "\u001e" + record(iden, set = mapOf("d.tdma" to 1)) { "I" } + "\u001e" + record(adj) { "A" }, 1_000)
        assertEquals(listOf(P25Iden(101, 102, 103, 104, 105, 106, 107, true)), r.site.value.plan)
        assertEquals(listOf(P25Neighbour(101, 102, 103, 104, 105, 106, 107, 108)), r.site.value.neighbours)
    }

    @Test fun mpt1327() {
        val f = fields("mpt1327Poll")
        // behind the fields of the snprintf: one count per message type, in the order of Mpt1327Decoder::Msg
        val msgs = File(cpp, "mpt1327.h").readText().substringAfter("enum Msg {").substringBefore("MsgCount")
            .lines().joinToString(" ") { it.substringBefore("//") }.split(',').map { it.trim() }.filter { it.isNotEmpty() }
        assertEquals("message types in the order of the C++ enum", msgs.map { it.removePrefix("Msg").uppercase() }, Mpt1327Message.entries.map { it.name.replace("_", "") })
        assertTrue("the record's loop over the message types", "i < Mpt1327Decoder::MsgCount" in jni.substringAfter("FN(mpt1327Poll)(").substringBefore("\nJNIEXPORT"))
        fun tail(n: Int) = (0 until n).joinToString("") { "\u001f${200 + it}" }
        fun read(raw: String) = Mpt1327Runner(scope()).also { it.handle(raw) }.let { mapOf("st" to it.stats.value) }
        val all = read(record(f) + tail(msgs.size))
        val without = verify("mpt1327Poll", f, all, read(record(f, ones = true) + tail(msgs.size)))
        assertEquals("the channel is shown as its kind", setOf("st.channel"), without)
        assertEquals(List(msgs.size) { 200L + it }, (all.getValue("st") as Mpt1327Stats).messages)
        assertEquals("a record one field short is not read", mapOf("st" to Mpt1327Stats()), read(record(f) + tail(msgs.size - 1)))
    }

    @Test fun hdlc4800() {
        val f = fields("hdlc4800Poll", 2)  // behind the two that write one SNR value as text
        val bins = Regex("""kLenBins = (\d+)""").find(File(cpp, "hdlc4800.h").readText())!!.groupValues[1].toInt()
        assertEquals("length bins on both sides", bins, Hdlc4800Stats.LENGTH_BINS)
        assertTrue("the record's loop over the length bins", "i < Hdlc4800Decoder::kLenBins" in jni.substringAfter("FN(hdlc4800Poll)(").substringBefore("\nJNIEXPORT"))
        fun tail(n: Int) = (0 until n).joinToString("") { "\u001f${200 + it}" }
        fun read(raw: String) = Hdlc4800Runner(scope()).also { it.handle(raw) }.let { mapOf("st" to it.stats.value) }
        val all = read(record(f) + tail(bins))
        val without = verify("hdlc4800Poll", f, all, read(record(f, ones = true) + tail(bins)))
        // the state (recognised, sparse) in one number and the modulation as its kind; the three SNR values under their names
        assertEquals(setOf("st.recognised ? 1 : st.sparse ? 2 : 0", "st.modulation", "snr[0]", "snr[1]", "snr[2]"), without)
        val st = all.getValue("st") as Hdlc4800Stats
        assertEquals(listOf(107f, 108f, 109f), listOf(st.snrDb, st.minSnrDb, st.maxSnrDb))
        assertEquals(List(bins) { 200L + it }, st.lengths)
        assertEquals("a record one field short is not read", mapOf("st" to Hdlc4800Stats()), read(record(f) + tail(bins - 1)))
    }
}
