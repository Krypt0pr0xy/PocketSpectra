// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

/**
 * One piece of third-party code or data in the APK, as listed in assets/licenses.json.
 * [license] is an SPDX expression, [copyright] the lines of the source files (never translated),
 * [noticeFile] an asset with the component's own notice, word for word.
 */
data class LicensedComponent(
    val id: String,
    val name: String,
    val version: String,
    val url: String,
    val kind: String,
    val path: String?,
    val maven: List<String>,
    val license: String,
    val copyright: List<String>,
    val notice: String?,
    val noticeFile: String?,
) {
    /** The licence identifiers of the expression, e.g. "Apache-2.0 WITH LLVM-exception AND MIT" → three. */
    val licenseIds: List<String> get() = Licenses.idsOf(license)
}

/** The component list of the app: the project's own licence, where the source is, every component. */
class Licenses(
    val projectName: String,
    val projectLicense: String,
    val source: String,
    /** SPDX identifier → asset file with the full licence text. */
    val texts: Map<String, String>,
    val components: List<LicensedComponent>,
) {
    fun component(id: String): LicensedComponent? = components.firstOrNull { it.id == id }

    companion object {
        const val FILE = "licenses.json"
        /** Kinds in the order of the screen. */
        val KINDS = listOf("app", "tool", "library", "data")

        fun load(ctx: Context): Licenses = parse(ctx.assets.open(FILE).bufferedReader().use { it.readText() })

        fun parse(json: String): Licenses {
            val o = JSONObject(json)
            val p = o.getJSONObject("project")
            val t = o.getJSONObject("texts")
            val c = o.getJSONArray("components")
            return Licenses(
                p.getString("name"), p.getString("license"), p.getString("source"),
                t.keys().asSequence().associateWith { t.getString(it) },
                (0 until c.length()).map { i ->
                    val e = c.getJSONObject(i)
                    LicensedComponent(
                        e.getString("id"), e.getString("name"), e.getString("version"), e.getString("url"),
                        e.getString("kind"), e.optString("path").ifEmpty { null }, e.optJSONArray("maven").strings(),
                        e.getString("license"), e.getJSONArray("copyright").strings(),
                        e.optString("notice").ifEmpty { null }, e.optString("noticeFile").ifEmpty { null },
                    )
                },
            )
        }

        private fun JSONArray?.strings(): List<String> = if (this == null) emptyList() else (0 until length()).map { getString(it) }

        fun idsOf(expression: String): List<String> =
            expression.split(' ', '(', ')').filter { it.isNotBlank() && it !in setOf("AND", "OR", "WITH") }
    }
}
