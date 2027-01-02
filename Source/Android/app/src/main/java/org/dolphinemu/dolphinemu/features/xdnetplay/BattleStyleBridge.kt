// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.features.xdnetplay

/**
 * Kotlin side of the battle-style group in
 * Source/Android/jni/NetPlay/NetPlayIndexBridge.cpp — the cosmetic selectors
 * (trainer models, battle music, battle location) for XD GBA-vs-GBA netplay.
 *
 * This is a thin accessor, deliberately: the option tables live ONLY in
 * UICommon/XDNetplay/BattleCustomizer.cpp and are fetched from native code, and
 * the actual AR-code assembly happens in shared core on the host at start time
 * (never here). The four host selections are stored in the native
 * MAIN_XD_STYLE_* config keys, which is exactly where the host-side assembly
 * reads them from — so a value set here is already "applied".
 *
 * An id of 0 always means "Game default" / "No preference": the corresponding
 * AR section is genuinely absent, never a write of the vanilla value.
 */
object BattleStyleBridge {
    /** One selectable option. Music/venue tables come tested-safe first, then
     *  [experimental] entries, so a dropdown can insert its divider at the
     *  first tier change. [hasPortrait] is model-only (null for music/venue):
     *  false means the game ships no pre-battle portrait for this model — it
     *  battles fine, but the connection and team screens show no close-up, and
     *  the dropdowns label it "(no portrait)" instead of any tier marking. */
    data class StyleOption(
        val id: Int,
        val name: String,
        val experimental: Boolean,
        val hasPortrait: Boolean? = null
    )

    /** "which" indices shared with the C++ side of the bridge. */
    const val SELECTION_HOST_MODEL = 0
    const val SELECTION_GUEST_MODEL_FALLBACK = 1
    const val SELECTION_MUSIC = 2
    const val SELECTION_VENUE = 3

    /** Trainer models the host/guest can appear as. */
    fun modelTable(): List<StyleOption> = parseTable(nativeGetModelTable())

    /** Battle background music streams. */
    fun musicTable(): List<StyleOption> = parseTable(nativeGetMusicTable())

    /** Battle locations (battlefield-table indices). */
    fun venueTable(): List<StyleOption> = parseTable(nativeGetVenueTable())

    /** Current selection for one of the SELECTION_* slots; 0 = game default. */
    fun getSelection(which: Int): Int = nativeGetSelection(which)

    /**
     * Persist a selection (0 = game default). Validated native-side against the
     * same tables the host's code assembly validates against; an unknown id is
     * stored as 0, never clamped.
     */
    fun setSelection(which: Int, id: Int) = nativeSetSelection(which, id)

    /** Flat [id, name, tier, portrait, ...] quads from the C++ tables
     *  (portrait "1"/"0" on models, "-" where the notion does not apply). */
    private fun parseTable(flat: Array<String>): List<StyleOption> =
        (flat.indices step 4).map {
            StyleOption(
                id = flat[it].toIntOrNull() ?: 0,
                name = flat[it + 1],
                experimental = flat[it + 2] == "experimental",
                hasPortrait = when (flat[it + 3]) {
                    "1" -> true
                    "0" -> false
                    else -> null
                }
            )
        }

    private external fun nativeGetModelTable(): Array<String>

    private external fun nativeGetMusicTable(): Array<String>

    private external fun nativeGetVenueTable(): Array<String>

    private external fun nativeGetSelection(which: Int): Int

    private external fun nativeSetSelection(which: Int, id: Int)

    /**
     * Writes the Battle Style code block for a SOLO boot. Netplay hosting does
     * this on its own inside nativeStartGame; the solo path bypasses that, so
     * the launcher calls this right before launching emulation. With every
     * selector on "Game default" it is a no-op.
     */
    fun prepareForBoot() = nativePrepareForBoot()

    private external fun nativePrepareForBoot()

    /**
     * Sets the next boot up as a practice battle against the bot on GBA 2, in
     * place of [prepareForBoot]. Returns null when the boot may go ahead, else
     * the reason to show the player.
     */
    fun preparePracticeBoot(): String? = nativePreparePracticeBoot().ifEmpty { null }

    private external fun nativePreparePracticeBoot(): String

    /** The same for a watched battle, the bot on both GBAs. [cancelPractice] takes it back too. */
    fun prepareWatchBoot(): String? = nativePrepareWatchBoot().ifEmpty { null }

    private external fun nativePrepareWatchBoot(): String

    /** Whether a watched battle is running: only then is there an "End battle". */
    fun isWatching(): Boolean = nativeIsWatching()

    private external fun nativeIsWatching(): Boolean

    /** The names of the two teams of a watched battle, from its boot to its end; else null. */
    fun watchedTeams(): Pair<String, String>? =
        nativeWatchedTeams().takeIf { it.size == 2 }?.let { it[0] to it[1] }

    private external fun nativeWatchedTeams(): Array<String>

    /** A Pokémon on the score of a watched battle; [status] is "par" and the like, or empty. */
    data class ScoreMon(
        val species: Int,
        val name: String,
        val hp: Int,
        val maxHp: Int,
        val status: String,
        val out: Boolean
    )

    /** Both sides of the watched battle as it stands, or null before it starts. */
    fun watchScore(): Pair<List<ScoreMon>, List<ScoreMon>>? {
        val sides = nativeWatchScore().toList().chunked(7).filter { it.size == 7 }
            .groupBy({ it[0] }) {
                ScoreMon(it[1].toInt(), it[2], it[3].toInt(), it[4].toInt(), it[5], it[6] == "1")
            }
        return (sides["0"] ?: return null) to (sides["1"] ?: return null)
    }

    private external fun nativeWatchScore(): Array<String>

    /** Whether the bot plays in this process: a practice or watched battle. */
    fun isBotBattle(): Boolean = nativeIsBotBattle()

    private external fun nativeIsBotBattle(): Boolean

    /** Takes back a practice or watch boot that never started. Does nothing while a game runs. */
    fun cancelPractice() = nativeCancelPractice()

    private external fun nativeCancelPractice()
}
