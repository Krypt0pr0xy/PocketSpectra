// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.mesh

/** Reads the fields of a protobuf message (wire format only); [fields] is null when the bytes are none. */
internal class Proto private constructor(private val list: List<Field>) {
    class Field(val no: Int, val wire: Int, val value: Long, val bytes: ByteArray?)

    val size get() = list.size
    /** Every field has one of the numbers [ok]. */
    fun only(ok: IntRange) = list.all { it.no in ok }
    private fun last(no: Int, wire: Int) = list.lastOrNull { it.no == no && it.wire == wire }
    fun varint(no: Int): Long? = last(no, 0)?.value
    fun int(no: Int): Int? = varint(no)?.toInt()
    fun bool(no: Int): Boolean = varint(no) == 1L
    fun fixed32(no: Int): Int? = last(no, 5)?.value?.toInt()
    fun float(no: Int): Float? = fixed32(no)?.let { Float.fromBits(it) }?.takeIf { it.isFinite() }
    fun bytes(no: Int): ByteArray? = last(no, 2)?.bytes
    fun all(no: Int): List<ByteArray> = list.filter { it.no == no && it.wire == 2 }.map { it.bytes!! }
    fun text(no: Int): String? = bytes(no)?.utf8()
    fun message(no: Int): Proto? = bytes(no)?.let(::parse)

    companion object {
        fun parse(b: ByteArray): Proto? {
            val out = ArrayList<Field>()
            var p = 0
            fun varint(): Long? {
                var v = 0L
                for (i in 0 until 10) {
                    if (p >= b.size) return null
                    val x = b.u8(p++)
                    v = v or ((x and 0x7F).toLong() shl (7 * i))
                    if (x < 0x80) return v
                }
                return null
            }
            while (p < b.size) {
                val tag = varint() ?: return null
                val no = (tag ushr 3).toInt()
                if (no <= 0 || tag ushr 3 > 0x1FFFFFFF) return null
                when (val wire = (tag and 7).toInt()) {
                    0 -> out += Field(no, 0, varint() ?: return null, null)
                    1, 5 -> {
                        val n = if (wire == 1) 8 else 4
                        if (p + n > b.size) return null
                        var v = 0L
                        for (i in 0 until n) v = v or (b.u8(p + i).toLong() shl (8 * i))
                        p += n
                        out += Field(no, wire, v, null)
                    }
                    2 -> {
                        val n = varint() ?: return null
                        if (n < 0 || n > b.size - p) return null
                        out += Field(no, 2, 0, b.copyOfRange(p, p + n.toInt()))
                        p += n.toInt()
                    }
                    else -> return null
                }
            }
            return Proto(out)
        }
    }
}
