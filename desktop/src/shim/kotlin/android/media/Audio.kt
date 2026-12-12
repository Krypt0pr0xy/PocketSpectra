// SPDX-License-Identifier: GPL-2.0-or-later
package android.media

/** Desktop sound has no focus to win or lose: every request is granted. */
class AudioManager {
    fun requestAudioFocus(r: AudioFocusRequest): Int = AUDIOFOCUS_REQUEST_GRANTED
    fun abandonAudioFocusRequest(r: AudioFocusRequest): Int = AUDIOFOCUS_REQUEST_GRANTED
    companion object {
        const val AUDIOFOCUS_GAIN = 1
        const val AUDIOFOCUS_LOSS = -1
        const val AUDIOFOCUS_LOSS_TRANSIENT = -2
        const val AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK = -3
        const val AUDIOFOCUS_REQUEST_GRANTED = 1
        const val AUDIOFOCUS_REQUEST_FAILED = 0
        const val AUDIOFOCUS_REQUEST_DELAYED = 2
    }
    fun interface OnAudioFocusChangeListener { fun onAudioFocusChange(change: Int) }
}

class AudioAttributes private constructor() {
    class Builder {
        fun setUsage(u: Int) = this
        fun setContentType(c: Int) = this
        fun build() = AudioAttributes()
    }
    companion object {
        const val USAGE_MEDIA = 1
        const val CONTENT_TYPE_MUSIC = 2
        const val CONTENT_TYPE_SPEECH = 1
    }
}

class AudioFocusRequest private constructor() {
    class Builder(gain: Int) {
        fun setAudioAttributes(a: AudioAttributes) = this
        fun setOnAudioFocusChangeListener(l: AudioManager.OnAudioFocusChangeListener) = this
        fun setOnAudioFocusChangeListener(l: (Int) -> Unit) = this
        fun setAcceptsDelayedFocusGain(b: Boolean) = this
        fun setWillPauseWhenDucked(b: Boolean) = this
        fun build() = AudioFocusRequest()
    }
}
