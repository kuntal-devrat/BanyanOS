package com.hexadecinull.vineos.ui.whatsnew

data class ReleaseNotes(val version: String, val body: String)

object ReleaseNotesParser {
    /** Splits a changelog into releases, one per "## version" heading, newest first as written. */
    fun parse(source: String): List<ReleaseNotes> {
        val releases = mutableListOf<ReleaseNotes>()
        var version: String? = null
        val body = StringBuilder()

        fun flush() {
            version?.let { releases += ReleaseNotes(it, body.toString().trim()) }
            body.clear()
        }

        for (line in source.lines()) {
            if (line.startsWith("## ")) {
                flush()
                version = line.removePrefix("## ").trim()
            } else if (version != null) {
                body.append(line).append('\n')
            }
        }
        flush()
        return releases
    }
}
