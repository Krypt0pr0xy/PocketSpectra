// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import app.pocketspectra.i18n.tr

import java.util.Locale

/** One computed length of an antenna element. */
data class AntennaPart(val label: String, val meters: Double)

/** One antenna type with its computed element lengths and a building hint. */
data class AntennaDesign(val name: String, val parts: List<AntennaPart>, val hint: String)

/**
 * Simple antenna length calculator. [k] is the shortening factor of the radiator
 * (thin wire about 0.95, tube/telescope about 0.97, 1.0 = theoretical free-space value).
 */
object AntennaCalc {
    const val C = 299_792_458.0

    /** Coaxial cable velocity factors for λ/4 stubs. */
    val COAX get() = listOf(tr("RG-58 / RG-213 (Vollisolation)") to 0.66, tr("Schaumstoff (z. B. H155, Aircell)") to 0.82)

    /** Free-space wavelength in metres. */
    fun wavelength(mhz: Double): Double = C / (mhz * 1e6)

    /** All antenna types for [mhz] with shortening factor [k]. */
    fun designs(mhz: Double, k: Double): List<AntennaDesign> {
        val l = wavelength(mhz)
        val q = l / 4 * k
        return listOf(
            AntennaDesign(
                tr("Dipol (λ/2)"),
                listOf(AntennaPart(tr("Gesamtlänge"), l / 2 * k), AntennaPart(tr("Jedes Element"), q)),
                tr("Zwei gleich lange Elemente, Kabel in der Mitte. Senkrecht für Flugfunk, Amateurfunk, AIS und DAB+; UKW-Rundfunk wird oft waagrecht abgestrahlt."),
            ),
            AntennaDesign(
                tr("Monopol / Groundplane (λ/4)"),
                listOf(AntennaPart(tr("Strahler"), q), AntennaPart(tr("4 Radiale je"), q * 1.05)),
                tr("Strahler senkrecht, Radiale schräg nach unten (ca. 45°). Auf einem Autodach oder Blech ersetzt die Fläche die Radiale."),
            ),
            AntennaDesign(
                tr("5/8-λ-Monopol"),
                listOf(AntennaPart(tr("Strahler"), l * 0.625 * k)),
                tr("Flacherer Abstrahlwinkel als λ/4, braucht aber eine Anpassspule am Fußpunkt und Radiale."),
            ),
            AntennaDesign(
                tr("V-Dipol (Wettersatelliten)"),
                listOf(AntennaPart(tr("Jedes Element"), q)),
                tr("Beide Elemente waagrecht im Winkel von 120°, die Öffnung zeigt nach Norden oder Süden."),
            ),
            AntennaDesign(
                tr("J-Pole"),
                listOf(AntennaPart(tr("Langes Element"), l * 0.75 * k), AntennaPart(tr("Kurzes Element"), q)),
                tr("Beide Elemente parallel und unten verbunden, Abstand ca. 2–5 cm. Kabel ca. λ/20 über der Verbindung anschließen und für bestes SWR verschieben."),
            ),
            AntennaDesign(
                tr("Koax-Viertelwelle (Sperrtopf/Stub)"),
                COAX.map { (name, vf) -> AntennaPart(name, l / 4 * vf) },
                tr("Länge für Kabel; der Verkürzungsfaktor des Kabels ersetzt hier den der Antenne."),
            ),
        )
    }

    /** "1,42 m", "52,1 cm", "6,8 cm", "8 mm" */
    fun format(m: Double): String = when {
        m >= 1.0 -> String.format(app.pocketspectra.i18n.I18n.locale, "%.2f m", m)
        m >= 0.01 -> String.format(app.pocketspectra.i18n.I18n.locale, "%.1f cm", m * 100)
        else -> String.format(app.pocketspectra.i18n.I18n.locale, "%.0f mm", m * 1000)
    }

    /** Parses "145,5" or "145.5" (MHz); null when outside 0.1–3000 MHz. */
    fun parseMhz(s: String): Double? = s.trim().replace(',', '.').toDoubleOrNull()?.takeIf { it in 0.1..3000.0 }
}
