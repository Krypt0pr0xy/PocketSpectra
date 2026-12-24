// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import android.app.DownloadManager
import android.content.Context
import androidx.test.core.app.ApplicationProvider
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.cancel
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/** The map download names the app, not the phone: without the header the download manager sends its own agent. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class OfflineMapsTest {
    @Test fun downloadSendsTheAppsUserAgent() {
        val ctx = ApplicationProvider.getApplicationContext<Context>()
        val scope = CoroutineScope(Dispatchers.Unconfined)
        try {
            val region = MAP_REGIONS.first()
            assertTrue(OfflineMapStore(ctx, scope).download(region, wifiOnly = false))
            val id = ctx.getSharedPreferences("offline_maps", Context.MODE_PRIVATE).getLong(region.id, -1)
            val req = shadowOf(shadowOf(ctx.getSystemService(DownloadManager::class.java)).getRequest(id))
            assertEquals(listOf("PocketSpectra-Android"), req.requestHeaders.filter { it.first == "User-Agent" }.map { it.second })
        } finally { scope.cancel() }
    }
}
