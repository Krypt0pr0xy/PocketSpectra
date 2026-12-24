// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import app.pocketspectra.i18n.tr

import android.annotation.SuppressLint
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ServiceInfo
import android.graphics.drawable.Icon
import android.media.AudioManager
import android.media.MediaMetadata
import android.media.session.MediaSession
import android.media.session.PlaybackState
import android.net.wifi.WifiManager
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat
import app.pocketspectra.sdr.Radio
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.launch
import kotlin.math.roundToInt

/** Keeps the process alive while the stick is in use (radio playing in the background). */
class RadioService : Service() {
    private var wakeLock: PowerManager.WakeLock? = null
    private val wifiLocks = mutableListOf<WifiManager.WifiLock>()
    private var snrJob: kotlinx.coroutines.Job? = null
    private var typeJob: kotlinx.coroutines.Job? = null
    /** The foreground service types in force, as last set by [goForeground]; -1 before and after a failure. */
    @Volatile private var foregroundTypes = -1
    /** Earphones pulled, Bluetooth speaker gone: without this the sound would go on from the loudspeaker. */
    private val noisyReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            if (i.action == AudioManager.ACTION_AUDIO_BECOMING_NOISY) Radio.soundRouteLost()
        }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    /** Creates the notification channel and goes to the foreground at once. */
    override fun onCreate() {
        super.onCreate()
        running = true
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL, tr("Empfang"), NotificationManager.IMPORTANCE_LOW).apply {
                description = tr("Zeigt an, dass der SDR-Stick aktiv ist")
            },
        )
        // go foreground at once: Android kills the app if this does not happen within a few seconds
        // of startForegroundService(), even if the service is stopped again right away
        goForeground()
        // held while receiving (radio, decoders, recordings can run for hours) and released in
        // onDestroy, so no timeout
        @SuppressLint("WakelockTimeout")
        val wl = getSystemService(PowerManager::class.java)
            .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "PocketSpectra:rx").apply { acquire() }
        wakeLock = wl
        if (Radio.source.value.network) acquireWifi()
        // SNR in the notification header: whole dB, at most every 2 s (Android throttles fast updates)
        // on the main thread, like onDestroy: no notify() after the service is gone; only the
        // notification changes, the media session (Bluetooth, car display) is not pushed again
        snrJob = Radio.scope.launch(kotlinx.coroutines.Dispatchers.Main.immediate) {
            Radio.snr.map { snrText(it) }.distinctUntilChanged().collect {
                refreshNotification(this@RadioService)
                kotlinx.coroutines.delay(2_000)
            }
        }
        // the foreground service type follows the sound: media playback only while sound plays
        // (also a data function with "Mithören" on); compared with the type last set, so a change
        // between goForeground() above and the first value here is not missed
        typeJob = Radio.scope.launch {
            Radio.playsSound.collect { sound -> if (serviceTypes(sound) != foregroundTypes) goForeground() }
        }
        session = MediaSession(this, "PocketSpectra").apply {
            setCallback(object : MediaSession.Callback() {
                override fun onSkipToNext() = Radio.skipStation(1)
                override fun onSkipToPrevious() = Radio.skipStation(-1)
                override fun onStop() = Radio.stop()
                override fun onPause() = Radio.stop()
            })
        }
        // sent by the system only: not open to other apps
        ContextCompat.registerReceiver(
            this, noisyReceiver, IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY), ContextCompat.RECEIVER_NOT_EXPORTED,
        )
        refresh(this)
    }

    /**
     * Stick on an rtl_tcp server: keep the WLAN at full speed. Without it Android puts the WLAN
     * into power saving when the screen goes off, and 30 Mbit/s for radio or DAB+ break down.
     */
    @Suppress("DEPRECATION")
    private fun acquireWifi() {
        val wm = applicationContext.getSystemService(WifiManager::class.java) ?: return
        runCatching {
            wifiLocks += wm.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "PocketSpectra:net")
            if (Build.VERSION.SDK_INT >= 29) wifiLocks += wm.createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "PocketSpectra:netll")
            wifiLocks.forEach { it.setReferenceCounted(false); it.acquire() }
        }.onFailure { AppLog.w("WLAN-Sperre nicht möglich: $it") }
    }

    /** Shows the ongoing notification (what is playing + stop button). */
    @SuppressLint("InlinedApi")  // ServiceCompat ignores the service type below API 29
    private fun goForeground() {
        val types = serviceTypes(Radio.playsSound.value)
        // only a type that is really in force is remembered: after a failure the next change of
        // the sound (or the next start command) tries again
        foregroundTypes = -1
        runCatching {
            ServiceCompat.startForeground(this, NOTIF_ID, build(this), types)
            foregroundTypes = types
        }.recoverCatching {
            // never leave the service without startForeground(): Android ends the app after a few seconds
            ServiceCompat.startForeground(
                this, NOTIF_ID, build(this), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK,
            )
            foregroundTypes = ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK
        }.onFailure { app.pocketspectra.AppLog.e("startForeground fehlgeschlagen: $it") }
    }

    /**
     * Stays in the foreground; the "Stopp" action of the notification ends everything
     * ([Radio.shutdown]), and lets the stick go unless the app is on screen (there the stick
     * stays ready, as after its own stop button).
     */
    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        goForeground()
        when (intent?.action) {
            ACTION_STOP -> {
                Radio.shutdown(release = !Radio.screenShown)
                stopSelf()
            }
            ACTION_PREV -> Radio.skipStation(-1)
            ACTION_NEXT -> Radio.skipStation(1)
            // the phone's media volume (the app itself has no volume control)
            ACTION_VOL_DOWN, ACTION_VOL_UP -> getSystemService(AudioManager::class.java).adjustStreamVolume(
                AudioManager.STREAM_MUSIC,
                if (intent.action == ACTION_VOL_UP) AudioManager.ADJUST_RAISE else AudioManager.ADJUST_LOWER,
                AudioManager.FLAG_SHOW_UI,
            )
        }
        return START_NOT_STICKY
    }

    /**
     * The app was swiped away in the recent apps: everything ends and the stick is let go
     * ([Radio.shutdown]), the service and its notification go. Home, Back or the screen turning
     * off do not come here: reception and sound go on in the background.
     */
    override fun onTaskRemoved(rootIntent: Intent?) {
        AppLog.i("App aus der Übersicht entfernt")
        Radio.shutdown()
        stopSelf()
        super.onTaskRemoved(rootIntent)
    }

    override fun onDestroy() {
        running = false
        snrJob?.cancel()
        typeJob?.cancel()
        runCatching { unregisterReceiver(noisyReceiver) }
        // a refresh() from a background thread may have posted it again after the stop
        getSystemService(NotificationManager::class.java).cancel(NOTIF_ID)
        wakeLock?.let { if (it.isHeld) it.release() }
        wifiLocks.forEach { if (it.isHeld) it.release() }
        wifiLocks.clear()
        session?.release()
        session = null
        super.onDestroy()
    }

    companion object {
        /**
         * Foreground service types: always "connected device" (the stick on USB or the rtl_tcp
         * server on the network is used while the screen is off), "media playback" in addition only
         * while sound plays ([Radio.playsSound]: radio, DAB+, digital voice with speech, and the
         * data functions with "Mithören" on). Silent decoders are not media playback.
         */
        @SuppressLint("InlinedApi")  // ServiceCompat ignores the service type below API 29
        internal fun serviceTypes(sound: Boolean): Int =
            ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE or
                (if (sound) ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK else 0)

        private const val CHANNEL = "rx"
        private const val NOTIF_ID = 1
        private const val ACTION_STOP = "app.pocketspectra.STOP"
        private const val ACTION_PREV = "app.pocketspectra.PREV"
        private const val ACTION_NEXT = "app.pocketspectra.NEXT"
        private const val ACTION_VOL_DOWN = "app.pocketspectra.VOLDOWN"
        private const val ACTION_VOL_UP = "app.pocketspectra.VOLUP"
        @Volatile private var running = false
        val isRunning: Boolean get() = running

        // media session: lock screen, Bluetooth headset and car buttons; lives with the service
        private var session: MediaSession? = null

        private fun action(ctx: Context, a: String, code: Int) = PendingIntent.getService(
            ctx, code, Intent(ctx, RadioService::class.java).setAction(a), PendingIntent.FLAG_IMMUTABLE,
        )

        /**
         * Ongoing notification. For radio and DAB+ it is a media notification (also shown on the
         * lock screen): station back / stop / station forward, plus quieter / louder.
         */
        private fun build(ctx: Context): Notification {
            val open = PendingIntent.getActivity(
                ctx, 0, Intent(ctx, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE,
            )
            val b = Notification.Builder(ctx, CHANNEL)
                .setSmallIcon(R.drawable.ic_notification)
                .setContentTitle(Radio.mediaTitle())
                .setContentText(subtitle())
                .setContentIntent(open)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setVisibility(Notification.VISIBILITY_PUBLIC)
            fun act(icon: Int, title: String, a: String, code: Int) =
                Notification.Action.Builder(Icon.createWithResource(ctx, icon), title, action(ctx, a, code)).build()
            val stop = act(android.R.drawable.ic_media_pause, tr("Stopp"), ACTION_STOP, 1)
            if (Radio.canSkip()) {
                b.addAction(act(R.drawable.ic_vol_down, tr("Leiser"), ACTION_VOL_DOWN, 4))
                b.addAction(act(android.R.drawable.ic_media_previous, tr("Sender zurück"), ACTION_PREV, 2))
                b.addAction(stop)
                b.addAction(act(android.R.drawable.ic_media_next, tr("Sender weiter"), ACTION_NEXT, 3))
                b.addAction(act(R.drawable.ic_vol_up, tr("Lauter"), ACTION_VOL_UP, 5))
                val style = Notification.MediaStyle().setShowActionsInCompactView(1, 2, 3)
                session?.let { style.setMediaSession(it.sessionToken) }
                b.setStyle(style)
            } else {
                b.addAction(stop)
            }
            return b.build()
        }

        /**
         * Second line with the SNR: media notifications (radio, DAB+) and the lock screen show
         * only title and artist of the session, not the header's sub text.
         */
        private fun subtitle(): String = listOfNotNull(Radio.mediaSubtitle(), snrText(Radio.snr.value)).joinToString(" · ")

        /** "SNR 12 dB" for the notification header, null while nothing measures. */
        private fun snrText(db: Float?): String? = db?.let { "SNR ${it.roundToInt()} dB" }

        private val main by lazy { android.os.Handler(android.os.Looper.getMainLooper()) }

        /**
         * Updates notification and lock screen (station, RDS/DAB text). From a background thread
         * (RDS, DAB) it is posted to the main thread and [running] is checked there, where
         * onDestroy runs: a notification can never be posted after the service has gone.
         */
        fun refresh(ctx: Context) {
            if (android.os.Looper.myLooper() != android.os.Looper.getMainLooper()) {
                val app = ctx.applicationContext
                main.post { refresh(app) }
                return
            }
            if (!running) return
            updateSession()
            refreshNotification(ctx)
        }

        /** The notification alone (SNR changes). */
        private fun refreshNotification(ctx: Context) {
            if (!running) return
            ctx.getSystemService(NotificationManager::class.java).notify(NOTIF_ID, build(ctx))
        }

        private fun updateSession() {
            val s = session ?: return
            s.setMetadata(
                MediaMetadata.Builder()
                    .putString(MediaMetadata.METADATA_KEY_TITLE, Radio.mediaTitle())
                    .putString(MediaMetadata.METADATA_KEY_ARTIST, subtitle())
                    .build(),
            )
            val playing = Radio.function.value != app.pocketspectra.sdr.Function.IDLE
            var actions = PlaybackState.ACTION_STOP or PlaybackState.ACTION_PAUSE or PlaybackState.ACTION_PLAY_PAUSE
            if (Radio.canSkip()) actions = actions or PlaybackState.ACTION_SKIP_TO_NEXT or PlaybackState.ACTION_SKIP_TO_PREVIOUS
            s.setPlaybackState(
                PlaybackState.Builder()
                    .setActions(actions)
                    .setState(if (playing) PlaybackState.STATE_PLAYING else PlaybackState.STATE_STOPPED, PlaybackState.PLAYBACK_POSITION_UNKNOWN, 1f)
                    .build(),
            )
            s.isActive = playing
        }
    }
}
