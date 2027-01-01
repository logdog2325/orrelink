// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.features.xdnetplay

import android.graphics.Bitmap
import android.util.LruCache
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import java.util.concurrent.ConcurrentHashMap
import org.dolphinemu.dolphinemu.services.GameFileCacheManager

/**
 * What the team screens show, from shared core (Source/Android/jni/NetPlay/NetPlayIndexBridge.cpp):
 * the bundled sample teams (one list per kind of format, so that no picker grows long), a summary
 * of a team with its rules result, and Pokémon pictures read from the player's own Emerald ROM.
 */
object TeamsBridge {
    data class SampleTeam(
        val name: String,
        val group: String,
        val author: String,
        val source: String,
        val text: String,
        /** The list it is in: one of [sampleTeamFormats]. */
        val format: Int
    )

    data class Mon(
        val species: Int,
        val name: String,
        val types: List<String>,
        val item: String,
        val ability: String,
        val nature: String,
        /** Index into [stats], -1 for a neutral nature. */
        val naturePlus: Int,
        val natureMinus: Int,
        val level: Int,
        val moves: List<String>,
        /** HP, Attack, Defense, Sp. Atk, Sp. Def, Speed. */
        val stats: List<Int>
    )

    data class Team(
        val hasRules: Boolean,
        val allowed: Boolean,
        val reason: String,
        val mons: List<Mon>
    )

    /** [bottom] = rows down to the lowest visible one, out of the image's height. */
    data class Sprite(val image: ImageBitmap, val bottom: Int)

    /** The formats with sample teams of their own, in picker order (Orre Colosseum first). */
    val sampleTeamFormats: List<Int> by lazy { nativeSampleTeamFormats().toList() }

    /** The one of [sampleTeamFormats] whose list a format shows; Orre Colosseum's by default. */
    fun sampleTeamsFormat(format: Int): Int = nativeSampleTeamsFormat(format)

    private val sampleLists = ConcurrentHashMap<Int, List<SampleTeam>>()

    /** The sample teams of the list [format] shows, read once a list. May be empty. */
    fun sampleTeams(format: Int): List<SampleTeam> {
        val list = sampleTeamsFormat(format)
        return sampleLists.getOrPut(list) {
            nativeSampleTeams(list).toList().chunked(5).filter { it.size == 5 }
                .map { SampleTeam(it[0], it[1], it[2], it[3], it[4], list) }
        }
    }

    /** The thread or page the teams of that list were collected from; "" when it names none. */
    fun sampleTeamsThread(format: Int): String = nativeSampleTeamsThread(format)

    /** The list a sample team of this name is in, null when there is none. Names are unique. */
    fun sampleTeamFormatOf(name: String): Int? =
        sampleTeamFormats.firstOrNull { list -> sampleTeams(list).any { it.name == name } }

    fun describe(text: String, format: Int): Team {
        val flat = nativeDescribeTeam(text, format)
        return Team(
            hasRules = flat[0] == "1",
            allowed = flat[1] == "1",
            reason = flat[2],
            mons = flat.drop(3).mapNotNull(::parseMon)
        )
    }

    private fun parseMon(line: String): Mon? {
        val fields = line.split('\n')
        if (fields.size != 11) return null
        fun list(field: String) = field.split('\t').filter { it.isNotEmpty() }
        return Mon(
            species = fields[0].toIntOrNull() ?: 0,
            name = fields[1],
            types = list(fields[2]),
            item = fields[3],
            ability = fields[4],
            nature = fields[5],
            naturePlus = fields[6].toIntOrNull() ?: -1,
            natureMinus = fields[7].toIntOrNull() ?: -1,
            level = fields[8].toIntOrNull() ?: 100,
            moves = list(fields[9]),
            stats = list(fields[10]).map { it.toIntOrNull() ?: 0 }
        )
    }

    private val sprites = LruCache<Int, Sprite>(256)

    /** The Pokémon's picture (64x64) or menu icon (32x32); null without a usable ROM. */
    fun sprite(species: Int, icon: Boolean): Sprite? {
        val key = species * 2 + if (icon) 1 else 0
        sprites.get(key)?.let { return it }
        val size = if (icon) 32 else 64
        val values = nativeSprite(species, icon) ?: return null
        if (values.size != size * size + 1) return null
        val bitmap = Bitmap.createBitmap(values, size, size, Bitmap.Config.ARGB_8888)
        return Sprite(bitmap.asImageBitmap(), values.last()).also { sprites.put(key, it) }
    }

    private val faces = LruCache<Int, ImageBitmap>(64)

    /** A trainer's picture (200x150) from the player's XD disc; null when it has none. */
    fun trainerFace(modelId: Int): ImageBitmap? {
        if (modelId == 0) return null
        faces.get(modelId)?.let { return it }
        val disc = GameFileCacheManager.getGameFileByGameId("GXXE01") ?: return null
        val values = nativeTrainerFace(disc.getPath(), modelId) ?: return null
        if (values.size != 200 * 150) return null
        return Bitmap.createBitmap(values, 200, 150, Bitmap.Config.ARGB_8888)
            .asImageBitmap().also { faces.put(modelId, it) }
    }

    private external fun nativeTrainerFace(path: String, modelId: Int): IntArray?

    private external fun nativeSampleTeams(format: Int): Array<String>

    private external fun nativeSampleTeamsThread(format: Int): String

    private external fun nativeSampleTeamsFormat(format: Int): Int

    private external fun nativeSampleTeamFormats(): IntArray

    private external fun nativeDescribeTeam(text: String, format: Int): Array<String>

    private external fun nativeSprite(species: Int, icon: Boolean): IntArray?
}
