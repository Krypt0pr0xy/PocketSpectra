// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import app.pocketspectra.i18n.tr
import android.app.AlarmManager
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.PowerManager
import app.pocketspectra.sdr.AutoRecorder
import app.pocketspectra.sdr.RecPlan

/**
 * Planned starts of the auto recorder through AlarmManager: exact when Android allows it (the
 * "Alarms & reminders" permission), otherwise within a few minutes. An exact alarm also lets the
 * app start its stick service from the background.
 */
class AutoRecAlarm(private val ctx: Context) : AutoRecorder.Alarm {
    private val am get() = ctx.getSystemService(AlarmManager::class.java)

    override val exact: Boolean
        get() = Build.VERSION.SDK_INT < 31 || am.canScheduleExactAlarms()

    private fun intent(id: Long) = PendingIntent.getBroadcast(
        ctx, id.toInt(), Intent(ctx, AutoRecReceiver::class.java).setAction(ACTION_FIRE).putExtra(EXTRA_ID, id),
        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
    )

    /** The notice a minute before the start (its own request code beside the start's). */
    private fun warnIntent(id: Long) = PendingIntent.getBroadcast(
        ctx, id.toInt() xor WARN_CODE, Intent(ctx, AutoRecReceiver::class.java).setAction(ACTION_WARN).putExtra(EXTRA_ID, id),
        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
    )

    override fun set(plan: RecPlan) {
        val pi = intent(plan.id)
        if (exact) am.setExactAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, plan.nextAt, pi)
        else am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, plan.nextAt, pi)
        val warnAt = plan.nextAt - AutoRecorder.WARN_BEFORE_MS
        if (warnAt > System.currentTimeMillis()) {
            if (exact) am.setExactAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, warnAt, warnIntent(plan.id))
            else am.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, warnAt, warnIntent(plan.id))
        }
        AppLog.i("Auto-Recorder: ${plan.name} geplant (${if (exact) "genau" else "ungefähr"})")
    }

    override fun cancel(id: Long) { am.cancel(intent(id)); am.cancel(warnIntent(id)) }

    override fun requestExact(ctx: Context) {
        if (Build.VERSION.SDK_INT < 31) return
        val i = Intent(android.provider.Settings.ACTION_REQUEST_SCHEDULE_EXACT_ALARM, android.net.Uri.parse("package:${ctx.packageName}"))
        runCatching { ctx.startActivity(i) }.onFailure { AppLog.w("Wecker-Einstellung: $it") }
    }

    companion object {
        const val ACTION_FIRE = "app.pocketspectra.AUTOREC_FIRE"
        const val ACTION_WARN = "app.pocketspectra.AUTOREC_WARN"
        const val ACTION_SKIP = "app.pocketspectra.AUTOREC_SKIP"
        private const val WARN_CODE = 0x40000000
        private const val CHANNEL = "autorec"
        private const val NOTIF_ID = 7

        /** The notice "starts in a minute" with "Überspringen" (null: removed). */
        fun notify(ctx: Context, u: AutoRecorder.Upcoming?) {
            val nm = ctx.getSystemService(android.app.NotificationManager::class.java)
            if (u == null) { nm.cancel(NOTIF_ID); return }
            nm.createNotificationChannel(android.app.NotificationChannel(CHANNEL, tr("Auto-Recorder"), android.app.NotificationManager.IMPORTANCE_HIGH))
            val skip = PendingIntent.getBroadcast(
                ctx, u.id.toInt() xor WARN_CODE xor 1, Intent(ctx, AutoRecReceiver::class.java).setAction(ACTION_SKIP).putExtra(EXTRA_ID, u.id),
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
            )
            val open = ctx.packageManager.getLaunchIntentForPackage(ctx.packageName)?.let {
                PendingIntent.getActivity(ctx, 0, it, PendingIntent.FLAG_IMMUTABLE)
            }
            val time = java.text.DateFormat.getTimeInstance(java.text.DateFormat.SHORT, app.pocketspectra.i18n.I18n.locale).format(java.util.Date(u.at))
            val n = android.app.Notification.Builder(ctx, CHANNEL)
                .setSmallIcon(R.drawable.ic_notification)
                .setContentTitle(tr("Auto-Recorder startet um {0}", time))
                .setContentText(tr("„{0}“ beendet den laufenden Empfang.", u.name))
                .setContentIntent(open)
                .setAutoCancel(true)
                .setTimeoutAfter(AutoRecorder.WARN_BEFORE_MS + 30_000)
                .addAction(android.app.Notification.Action.Builder(null, tr("Überspringen"), skip).build())
                .build()
            runCatching { nm.notify(NOTIF_ID, n) }
        }
        const val EXTRA_ID = "id"
    }
}

/** Starts a planned program; after a reboot or an app update the alarms are set again. */
class AutoRecReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        when (intent.action) {
            AutoRecAlarm.ACTION_FIRE -> {
                // keeps the CPU awake until the stick service holds its own lock
                context.getSystemService(PowerManager::class.java)
                    .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "PocketSpectra:autorec").acquire(60_000)
                AutoRecorder.fire(intent.getLongExtra(AutoRecAlarm.EXTRA_ID, -1))
            }
            AutoRecAlarm.ACTION_WARN -> AutoRecorder.warn(intent.getLongExtra(AutoRecAlarm.EXTRA_ID, -1))
            AutoRecAlarm.ACTION_SKIP -> AutoRecorder.skip(intent.getLongExtra(AutoRecAlarm.EXTRA_ID, -1))
            else -> AutoRecorder.rearm()  // boot, app update, exact-alarm permission changed
        }
    }
}

/** Report files on Android: browser, share sheet, the print dialog ("Save as PDF"). */
object AndroidReportView : ReportView.Impl {
    private fun uri(ctx: Context, f: java.io.File) = androidx.core.content.FileProvider.getUriForFile(ctx, "${ctx.packageName}.files", f)

    override fun open(ctx: Context, f: java.io.File) {
        val i = Intent(Intent.ACTION_VIEW).setDataAndType(uri(ctx, f), "text/html").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        runCatching { ctx.startActivity(Intent.createChooser(i, null)) }.onFailure { AppLog.w("Bericht öffnen: $it") }
    }

    override fun share(ctx: Context, f: java.io.File) {
        val i = Intent(Intent.ACTION_SEND).setType("text/html").putExtra(Intent.EXTRA_STREAM, uri(ctx, f)).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        runCatching { ctx.startActivity(Intent.createChooser(i, null)) }.onFailure { AppLog.w("Bericht teilen: $it") }
    }

    /** Loads the report into an off-screen WebView and hands it to Android's print dialog. */
    override val print: ((Context, java.io.File) -> Unit) = { ctx, f ->
        runCatching {
            val web = android.webkit.WebView(ctx)
            web.webViewClient = object : android.webkit.WebViewClient() {
                override fun onPageFinished(view: android.webkit.WebView, url: String?) {
                    val pm = ctx.getSystemService(android.print.PrintManager::class.java)
                    val name = f.nameWithoutExtension
                    pm.print(name, view.createPrintDocumentAdapter(name), android.print.PrintAttributes.Builder().build())
                }
            }
            web.loadDataWithBaseURL(null, f.readText(), "text/html", "utf-8", null)
        }.onFailure { AppLog.w("Bericht drucken: $it") }
    }
}
