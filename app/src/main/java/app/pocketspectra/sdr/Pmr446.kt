// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

/**
 * The PMR446 channel plan of ECC/DEC/(15)05 (amended 2 March 2018), decides 2 and 4: the whole
 * band 446.0–446.2 MHz, analogue on 12.5 kHz from 446.00625 MHz, digital since 1 January 2018 on
 * 6.25 kHz from 446.003125 MHz (dPMR, ETSI TS 102 490) and on 12.5 kHz from 446.00625 MHz (DMR
 * Tier I, ETSI TS 102 361-1). Before 2018 digital PMR446 had only the upper half, 446.1–446.2 MHz.
 * https://docdb.cept.org/document/448
 */
object Pmr446 {
    /** 6.25 kHz channels (dPMR446): 32, 446.003125 to 446.196875 MHz. */
    const val FIRST_6K25 = 446_003_125L
    const val LAST_6K25 = 446_196_875L
    const val RASTER_6K25 = 6_250

    /** 12.5 kHz channels (analogue PMR446 and DMR Tier I): 16, 446.00625 to 446.19375 MHz. */
    const val FIRST_12K5 = 446_006_250L
    const val LAST_12K5 = 446_193_750L
    const val RASTER_12K5 = 12_500

    /** The 32 dPMR446 channels, lowest first. */
    val dpmrChannels: List<Long> = VoiceRange.channels(FIRST_6K25, LAST_6K25, RASTER_6K25)
}
