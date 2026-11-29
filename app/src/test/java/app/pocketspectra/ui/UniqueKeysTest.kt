// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import org.junit.Assert.assertEquals
import org.junit.Test

/** List keys stay unique when two items have the same content (a duplicate key crashes LazyColumn). */
class UniqueKeysTest {
    @Test fun differentItemsKeepTheirKeys() {
        assertEquals(listOf("a", "b", "c"), uniqueKeys(listOf("a", "b", "c")) { it })
    }

    @Test fun equalItemsGetDifferentKeys() {
        val keys = uniqueKeys(listOf("a", "b", "a", "a")) { it }
        assertEquals(listOf("a", "b", "a#1", "a#2"), keys)
        assertEquals(keys.size, keys.toSet().size)
    }
}
