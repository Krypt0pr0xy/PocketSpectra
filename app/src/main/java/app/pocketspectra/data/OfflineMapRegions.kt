// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import app.pocketspectra.i18n.N
import app.pocketspectra.i18n.tr

/** A region for which an offline street map (Mapsforge v5, © OpenStreetMap contributors) exists. */
data class MapRegion(val id: String, val nameDe: String, val path: String, val groupDe: String) {
    val name: String get() = tr(nameDe)
    val group: String get() = tr(groupDe)
}

internal const val BASE = "https://download.mapsforge.org/maps/v5/"

/** Regions offered for download (German states, neighbouring countries). */
val MAP_REGIONS: List<MapRegion> = listOf(
    "baden-wuerttemberg" to N("Baden-Württemberg"), "bayern" to N("Bayern"), "berlin" to N("Berlin"),
    "brandenburg" to N("Brandenburg"), "bremen" to N("Bremen"), "hamburg" to N("Hamburg"), "hessen" to N("Hessen"),
    "mecklenburg-vorpommern" to N("Mecklenburg-Vorpommern"), "niedersachsen" to N("Niedersachsen"),
    "nordrhein-westfalen" to N("Nordrhein-Westfalen"), "rheinland-pfalz" to N("Rheinland-Pfalz"),
    "saarland" to N("Saarland"), "sachsen" to N("Sachsen"), "sachsen-anhalt" to N("Sachsen-Anhalt"),
    "schleswig-holstein" to N("Schleswig-Holstein"), "thueringen" to N("Thüringen"),
).map { (id, name) -> MapRegion(id, name, "europe/germany/$id.map", N("Deutschland")) } + listOf(
    "austria" to N("Österreich"), "switzerland" to N("Schweiz"), "liechtenstein" to N("Liechtenstein"),
    "luxembourg" to N("Luxemburg"), "netherlands" to N("Niederlande"), "belgium" to N("Belgien"),
    "denmark" to N("Dänemark"), "czech-republic" to N("Tschechien"), "poland" to N("Polen"),
).map { (id, name) -> MapRegion(id, name, "europe/$id.map", N("Nachbarländer")) }

/** Progress of a running download. */
data class MapDownload(val region: String, val done: Long, val total: Long, val failed: Boolean = false)

