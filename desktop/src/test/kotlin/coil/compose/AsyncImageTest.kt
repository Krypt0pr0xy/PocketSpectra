// SPDX-License-Identifier: GPL-2.0-or-later
package coil.compose

import java.io.ByteArrayInputStream
import java.nio.file.Files
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull
import kotlin.test.assertTrue

class AsyncImageTest {
    @Test fun httpsIsFetched() {
        var asked: String? = null
        val bytes = imageBytes("https://example.org/a.jpg", max = 10) { asked = it; ByteArrayInputStream(ByteArray(10)) }
        assertEquals("https://example.org/a.jpg", asked)
        assertEquals(10, bytes?.size)
    }

    @Test fun plainHttpIsNotFetched() {
        var asked = 0
        assertNull(imageBytes("http://example.org/a.jpg") { asked++; ByteArrayInputStream(ByteArray(4)) })
        assertEquals(0, asked)
    }

    @Test fun anAnswerBeyondTheLimitIsGivenUp() {
        // a stream without end: it must not be read whole
        val endless = object : java.io.InputStream() {
            var read = 0L
            override fun read(): Int { read++; return 0 }
        }
        assertNull(imageBytes("https://example.org/huge", max = 1000) { endless })
        assertTrue(endless.read in 1001L..20_000L, "${endless.read} bytes read")
    }

    @Test fun filesAreReadAsBefore() {
        val f = Files.createTempFile("img", ".bin").toFile().apply { deleteOnExit(); writeBytes(ByteArray(7)) }
        assertEquals(7, imageBytes(f)?.size)
        assertEquals(7, imageBytes(f.absolutePath)?.size)
        assertNull(imageBytes(42))
    }
}
