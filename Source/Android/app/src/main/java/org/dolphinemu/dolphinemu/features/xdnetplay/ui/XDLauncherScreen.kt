// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.features.xdnetplay.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.dolphinemu.dolphinemu.R
import org.dolphinemu.dolphinemu.features.xdnetplay.BattleStyleBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.FormatBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.SaveImportBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.TeamsBridge

/**
 * What the Save Files card shows for one GBA socket. Assembled by
 * XDLauncherActivity.describeSaveSlot from the save file itself (game +
 * trainer are parsed from disk, so the row cannot disagree with what would
 * actually boot) plus the ImportedSave config key and the .preimport backup.
 */
data class SaveSlotUiState(
    /** e.g. "Team editor save (default) — Emerald, trainer LOGAN". */
    val stateText: String,
    /** True once an import happened (backup exists or config key set). */
    val restoreEnabled: Boolean
)

/** What "Watch a battle" plays: each side's team ("" = random) and trainer, music and location. */
data class WatchSetup(
    val team1: String = "",
    val team2: String = "",
    val model1: Int = 0,
    val model2: Int = 0,
    val music: Int = 0,
    val venue: Int = 0
)

@Composable
fun XDLauncherScreen(
    initialized: Boolean,
    xdGameFound: Boolean,
    emeraldRomSet: Boolean,
    teamSavesReady: Boolean,
    controllerMapped: Boolean,
    biosLinkReady: Boolean,
    statusMessage: String?,
    saveSlotPort2: SaveSlotUiState?,
    saveSlotPort3: SaveSlotUiState?,
    saveFilesMessage: String?,
    saveFilesMessageIsError: Boolean,
    onImportSave: (Int) -> Unit,
    onRestoreDefaultSave: (Int) -> Unit,
    onPickXdFolder: () -> Unit,
    onPickGbaBios: () -> Unit,
    onPickEmeraldRom: () -> Unit,
    onTeamEditor: () -> Unit,
    onUseTeam: (String) -> Unit,
    onPlayXd: () -> Unit,
    onPracticeBattle: () -> Unit,
    practiceName: String,
    practiceModelId: Int,
    practiceTeam: String,
    onPracticeOpponentChanged: (String, Int, String) -> Unit,
    onResetPracticeOpponent: () -> Unit,
    onWatchBattle: () -> Unit,
    watchRefusal: String?,
    onOpenWatch: () -> Unit,
    watchSetup: WatchSetup,
    onWatchSetupChanged: (WatchSetup) -> Unit,
    onBattle: () -> Unit,
    modelOptions: List<BattleStyleBridge.StyleOption>,
    musicOptions: List<BattleStyleBridge.StyleOption>,
    venueOptions: List<BattleStyleBridge.StyleOption>,
    hostModelId: Int,
    guestModelId: Int,
    musicId: Int,
    venueId: Int,
    onHostModelChanged: (Int) -> Unit,
    onGuestModelChanged: (Int) -> Unit,
    onMusicChanged: (Int) -> Unit,
    onVenueChanged: (Int) -> Unit,
    formatId: Int,
    onFormatChanged: (Int) -> Unit,
    timerEnabled: Boolean,
    onTimerEnabledChanged: (Boolean) -> Unit,
    timerTurnSeconds: Int,
    onTimerTurnSecondsChanged: (Int) -> Unit,
    timerGameMinutes: Int,
    onTimerGameMinutesChanged: (Int) -> Unit,
    onSearchForMatch: () -> Unit,
    searching: Boolean,
    onFindBattles: () -> Unit,
    onOpenSettings: () -> Unit,
    onOpenDolphin: () -> Unit,
    onShareDetectLog: () -> Unit,
    onLastBattle: () -> Unit
) {
    var page by rememberSaveable { mutableStateOf(LauncherPage.Home) }
    BackHandler(enabled = page != LauncherPage.Home) { page = LauncherPage.Home }
    val canPlay = xdGameFound && biosLinkReady

    SeaBackground {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .safeDrawingPadding()
                .padding(horizontal = 20.dp, vertical = 12.dp)
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    text = page.title,
                    fontSize = 28.sp,
                    fontWeight = FontWeight.Bold,
                    modifier = Modifier.weight(1f)
                )
                if (page != LauncherPage.Home) {
                    OutlinedButton(onClick = { page = LauncherPage.Home }) { Text("Back") }
                }
            }
            Spacer(Modifier.height(10.dp))
            if (!initialized) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    CircularProgressIndicator()
                    Spacer(Modifier.width(12.dp))
                    Text("Setting things up...")
                }
                return@Column
            }
            when (page) {
                LauncherPage.Home -> TwoColumns(
                    left = {
                        MenuRow(
                            title = "Battle",
                            detail = "Host a room, or join with a code",
                            onClick = onBattle,
                            enabled = canPlay,
                            selected = canPlay
                        )
                        // No codes to trade: joins whoever is already waiting, or becomes the room
                        // that the next person's search finds.
                        MenuRow(
                            title = "Search for match",
                            detail = if (searching) "Searching..." else
                                "Find someone who is waiting for a battle",
                            onClick = onSearchForMatch,
                            enabled = canPlay && !searching
                        ) {
                            if (searching) {
                                CircularProgressIndicator(Modifier.size(20.dp), strokeWidth = 2.dp)
                            }
                        }
                        // Same conditions as Battle: joining without the official BIOS is exactly
                        // the silent GBA-not-detected session the set-up check exists to prevent.
                        MenuRow(
                            title = "Public rooms",
                            detail = "See every open room",
                            onClick = onFindBattles,
                            enabled = canPlay
                        )
                        // The count is that of the format's own sample teams; there may be none.
                        val sampleCount = TeamsBridge.sampleTeams(formatId).size
                        MenuRow(
                            title = "Teams",
                            detail = if (sampleCount > 0) {
                                "Your teams and $sampleCount sample teams"
                            } else {
                                "Your teams"
                            },
                            onClick = { page = LauncherPage.Teams }
                        )
                        MenuRow(
                            title = "Battle settings",
                            detail = "Format, timer, trainers, music, location",
                            onClick = { page = LauncherPage.Settings }
                        )
                        MenuRow(
                            title = "Play solo",
                            detail = "Start Pokémon XD on this device",
                            onClick = onPlayXd,
                            enabled = canPlay
                        )
                        // The bot plays the second GBA, so both need the Emerald ROM.
                        MenuRow(
                            title = "Practice battle",
                            detail = "Battle a bot offline",
                            onClick = onPracticeBattle,
                            enabled = canPlay && emeraldRomSet
                        )
                        val botName =
                            practiceName.ifBlank { XDLauncherActivity.PRACTICE_DEFAULT_NAME }
                        // A sample team of another format's list is not played: random then.
                        val teamPlays = remember(practiceTeam, formatId, page) {
                            practiceTeam.isNotEmpty() &&
                                (TeamsBridge.sampleTeams(formatId).any { it.name == practiceTeam } ||
                                    practiceTeam in SaveImportBridge.listSavedTeams())
                        }
                        val botTeam = if (teamPlays) practiceTeam else "random sample team"
                        MenuRow(
                            title = "Change opponent",
                            detail = "$botName, $botTeam",
                            onClick = { page = LauncherPage.Opponent }
                        )
                        MenuRow(
                            title = "Watch a battle",
                            detail = "CHOBOT against CHOBOT",
                            onClick = {
                                onOpenWatch()
                                page = LauncherPage.Watch
                            },
                            enabled = canPlay && emeraldRomSet
                        )
                    },
                    right = {
                        SeaPanel("Next battle") {
                            val styles = listOf(
                                "Format" to FormatBridge.displayName(formatId),
                                "Trainer" to modelOptions.nameOf(hostModelId),
                                "Music" to musicOptions.nameOf(musicId),
                                "Location" to venueOptions.nameOf(venueId)
                            )
                            styles.forEach { (label, value) ->
                                Row(Modifier.padding(vertical = 2.dp)) {
                                    Text(label, color = XDColors.TextDim, modifier = Modifier.width(84.dp))
                                    Text(value)
                                }
                            }
                        }
                        SeaPanel("Set-up check") {
                            listOf(
                                "Pokémon XD" to xdGameFound,
                                "Emerald ROM" to emeraldRomSet,
                                "GBA BIOS" to biosLinkReady,
                                "Controller" to controllerMapped,
                                "Team saves" to teamSavesReady
                            ).forEach { (label, ok) ->
                                Row(verticalAlignment = Alignment.CenterVertically) {
                                    Icon(
                                        imageVector = if (ok) Icons.Default.Check else Icons.Default.Close,
                                        contentDescription = if (ok) "Ready" else "Missing",
                                        tint = if (ok) XDColors.Good else XDColors.Bad,
                                        modifier = Modifier.size(20.dp)
                                    )
                                    Spacer(Modifier.width(8.dp))
                                    Text(label)
                                }
                            }
                            if (statusMessage != null) Text(statusMessage, color = XDColors.Bad)
                            OutlinedButton(onClick = { page = LauncherPage.Setup }) { Text("Open set-up") }
                        }
                        Row(Modifier.horizontalScroll(rememberScrollState())) {
                            TextButton(onClick = onLastBattle) { Text("Battle records") }
                            TextButton(onClick = onShareDetectLog) { Text("Share log") }
                            TextButton(onClick = onOpenSettings) { Text("Settings") }
                            TextButton(onClick = onOpenDolphin) { Text("Full Dolphin") }
                        }
                    }
                )

                LauncherPage.Teams -> TeamsPage(formatId, onUseTeam = onUseTeam, onOpenSaves = onTeamEditor)

                // The guest picks their own trainer in the room's Submit Team sheet; the guest
                // trainer here is only the fallback when they never do. The styles become one
                // synced code at Start, and the format is enforced when this device hosts.
                LauncherPage.Settings -> Column(Modifier.verticalScroll(rememberScrollState())) {
                    BattleStyleCard(
                        modelOptions = modelOptions,
                        musicOptions = musicOptions,
                        venueOptions = venueOptions,
                        hostModelId = hostModelId,
                        guestModelId = guestModelId,
                        musicId = musicId,
                        venueId = venueId,
                        onHostModelChanged = onHostModelChanged,
                        onGuestModelChanged = onGuestModelChanged,
                        onMusicChanged = onMusicChanged,
                        onVenueChanged = onVenueChanged,
                        formatId = formatId,
                        onFormatChanged = onFormatChanged,
                        timerEnabled = timerEnabled,
                        onTimerEnabledChanged = onTimerEnabledChanged,
                        timerTurnSeconds = timerTurnSeconds,
                        onTimerTurnSecondsChanged = onTimerTurnSecondsChanged,
                        timerGameMinutes = timerGameMinutes,
                        onTimerGameMinutesChanged = onTimerGameMinutesChanged
                    )
                }

                LauncherPage.Opponent -> PracticeOpponentPage(
                    name = practiceName,
                    modelId = practiceModelId,
                    team = practiceTeam,
                    formatId = formatId,
                    modelOptions = modelOptions,
                    onChanged = onPracticeOpponentChanged,
                    onReset = onResetPracticeOpponent
                )

                LauncherPage.Watch -> WatchPage(
                    setup = watchSetup,
                    formatId = formatId,
                    modelOptions = modelOptions,
                    musicOptions = musicOptions,
                    venueOptions = venueOptions,
                    refusal = watchRefusal,
                    onChanged = onWatchSetupChanged,
                    onWatch = onWatchBattle
                )

                LauncherPage.Setup -> TwoColumns(
                    left = {
                        ReadinessCard(
                            xdGameFound = xdGameFound,
                            emeraldRomSet = emeraldRomSet,
                            teamSavesReady = teamSavesReady,
                            controllerMapped = controllerMapped,
                            biosLinkReady = biosLinkReady,
                            onPickXdFolder = onPickXdFolder,
                            onPickGbaBios = onPickGbaBios,
                            onPickEmeraldRom = onPickEmeraldRom,
                            onOpenSettings = onOpenSettings
                        )
                        if (statusMessage != null) Text(statusMessage, color = XDColors.Bad)
                    },
                    right = {
                        SaveFilesCard(
                            port2 = saveSlotPort2,
                            port3 = saveSlotPort3,
                            message = saveFilesMessage,
                            messageIsError = saveFilesMessageIsError,
                            onImport = onImportSave,
                            onRestore = onRestoreDefaultSave
                        )
                        // Tester switch: record every message between XD and the GBAs next to the
                        // session log. Share log sends the newest one.
                        var recordLink by remember {
                            mutableStateOf(SaveImportBridge.getRecordLinkTraffic())
                        }
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Switch(
                                checked = recordLink,
                                onCheckedChange = {
                                    recordLink = it
                                    SaveImportBridge.setRecordLinkTraffic(it)
                                }
                            )
                            Spacer(Modifier.width(8.dp))
                            Text("Record link traffic (for testers; big files)")
                        }
                    }
                )
            }
        }
    }
}

private enum class LauncherPage(val title: String) {
    Home("OrreLink"), Teams("Teams"), Settings("Battle settings"), Opponent("Practice opponent"),
    Watch("Watch a battle"), Setup("Set-up")
}

private fun List<BattleStyleBridge.StyleOption>.nameOf(id: Int): String =
    find { it.id == id }?.name ?: "Game default"

/** Side by side when there is room, one under the other on a phone held upright. */
@Composable
private fun TwoColumns(
    left: @Composable ColumnScope.() -> Unit,
    right: @Composable ColumnScope.() -> Unit
) {
    BoxWithConstraints {
        val gap = Arrangement.spacedBy(8.dp)
        if (maxWidth >= 640.dp) {
            Row(horizontalArrangement = Arrangement.spacedBy(16.dp)) {
                Column(
                    Modifier.weight(0.58f).fillMaxHeight().verticalScroll(rememberScrollState()),
                    verticalArrangement = gap, content = left
                )
                Column(
                    Modifier.weight(0.42f).fillMaxHeight().verticalScroll(rememberScrollState()),
                    verticalArrangement = gap, content = right
                )
            }
        } else {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = gap) {
                left()
                right()
            }
        }
    }
}

/** The teams a bot can play. */
@Composable
private fun BotTeamDropdown(
    team: String,
    formatId: Int,
    modifier: Modifier = Modifier,
    description: String? = null,
    saved: List<String> = remember { SaveImportBridge.listSavedTeams() },
    onSelected: (String) -> Unit
) {
    // "" is the random pick. A saved team named like a listed sample team is left out: shared
    // core would use the sample. Only the sample teams of the current format are listed; a team from
    // another format's list shows as random and stays stored until the player picks here.
    val teams = remember(formatId, saved) {
        val samples = TeamsBridge.sampleTeams(formatId).map { it.name }
        listOf("") +
            saved.filter { it !in samples } +
            samples
    }
    // The format picker is a plain list of numbered names; here the number is the place in the
    // list.
    FormatDropdown(
        label = "Team",
        formats = teams.mapIndexed { index, entry ->
            index to entry.ifEmpty { "Random sample team" }
        },
        selectedId = teams.indexOf(team).coerceAtLeast(0),
        fallbackId = 0,
        onSelected = { onSelected(teams[it]) },
        modifier = modifier.fillMaxWidth(),
        description = description
    )
}

/** "Watch a battle": the bot on both sides. Each change is saved at once. */
@Composable
private fun WatchPage(
    setup: WatchSetup,
    formatId: Int,
    modelOptions: List<BattleStyleBridge.StyleOption>,
    musicOptions: List<BattleStyleBridge.StyleOption>,
    venueOptions: List<BattleStyleBridge.StyleOption>,
    refusal: String?,
    onChanged: (WatchSetup) -> Unit,
    onWatch: () -> Unit
) {
    WatchTeamsOnSecondScreen(setup, formatId)
    var saved by remember { mutableStateOf(SaveImportBridge.listSavedTeams()) }
    // The side a team is being submitted for, 0 for none.
    var submitFor by rememberSaveable { mutableStateOf(0) }
    if (submitFor != 0) {
        SubmitTeamDialog(
            formatId = formatId,
            onDismiss = { submitFor = 0 },
            onSubmitted = { name ->
                saved = SaveImportBridge.listSavedTeams()
                onChanged(if (submitFor == 1) setup.copy(team1 = name) else setup.copy(team2 = name))
                submitFor = 0
            }
        )
    }
    TwoColumns(
        left = {
            // The names shared core gives the two (WatchBattle::NAMES).
            SeaPanel("CHOBOT") {
                WatchedPlayer(
                    "CHOBOT", setup.model1, setup.team1, formatId, saved, modelOptions,
                    onModel = { onChanged(setup.copy(model1 = it)) },
                    onTeam = { onChanged(setup.copy(team1 = it)) },
                    onSubmit = { submitFor = 1 }
                )
            }
            SeaPanel("CHOBOT2") {
                WatchedPlayer(
                    "CHOBOT2", setup.model2, setup.team2, formatId, saved, modelOptions,
                    onModel = { onChanged(setup.copy(model2 = it)) },
                    onTeam = { onChanged(setup.copy(team2 = it)) },
                    onSubmit = { submitFor = 2 }
                )
            }
        },
        right = {
            SeaPanel(null) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    BattleStyleDropdown(
                        label = stringResource(R.string.xd_style_music),
                        options = musicOptions,
                        selectedId = setup.music,
                        defaultLabel = stringResource(R.string.xd_style_game_default),
                        onSelected = { onChanged(setup.copy(music = it)) },
                        modifier = Modifier.fillMaxWidth()
                    )
                    BattleStyleDropdown(
                        label = stringResource(R.string.xd_style_venue),
                        options = venueOptions,
                        selectedId = setup.venue,
                        defaultLabel = stringResource(R.string.xd_style_game_default),
                        onSelected = { onChanged(setup.copy(venue = it)) },
                        modifier = Modifier.fillMaxWidth()
                    )
                    Row {
                        Text("Format", color = XDColors.TextDim, modifier = Modifier.width(84.dp))
                        Text(FormatBridge.displayName(formatId))
                    }
                    Text(
                        "Go through XD's menus with your controller, the bots do the rest.",
                        style = MaterialTheme.typography.bodySmall,
                        color = XDColors.TextDim
                    )
                    Button(onClick = onWatch, modifier = Modifier.fillMaxWidth()) {
                        Text("Watch battle")
                    }
                    if (refusal != null) Text(refusal, color = XDColors.Bad)
                }
            }
        }
    )
}

@Composable
private fun WatchedPlayer(
    name: String,
    modelId: Int,
    team: String,
    formatId: Int,
    saved: List<String>,
    modelOptions: List<BattleStyleBridge.StyleOption>,
    onModel: (Int) -> Unit,
    onTeam: (String) -> Unit,
    onSubmit: () -> Unit
) {
    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
        BattleStyleDropdown(
            label = "Trainer",
            options = modelOptions,
            selectedId = modelId,
            defaultLabel = stringResource(R.string.xd_style_game_default),
            onSelected = onModel,
            modifier = Modifier.fillMaxWidth(),
            description = "Trainer of $name"
        )
        Row(verticalAlignment = Alignment.CenterVertically) {
            BotTeamDropdown(
                team, formatId, Modifier.weight(1f), "Team of $name", saved, onTeam
            )
            Spacer(Modifier.width(8.dp))
            OutlinedButton(onClick = onSubmit) { Text("Submit team") }
        }
    }
}

/** The practice bot's name, trainer and team. Each change is saved at once. */
@Composable
private fun PracticeOpponentPage(
    name: String,
    modelId: Int,
    team: String,
    formatId: Int,
    modelOptions: List<BattleStyleBridge.StyleOption>,
    onChanged: (String, Int, String) -> Unit,
    onReset: () -> Unit
) {
    Column(Modifier.verticalScroll(rememberScrollState())) {
        SeaPanel(null) {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                OutlinedTextField(
                    value = name,
                    onValueChange = { onChanged(it.take(7), modelId, team) },
                    singleLine = true,
                    label = { Text("Name") },
                    modifier = Modifier.fillMaxWidth()
                )
                BattleStyleDropdown(
                    label = "Trainer",
                    options = modelOptions,
                    selectedId = modelId,
                    defaultLabel = "Guest model from Battle settings",
                    onSelected = { onChanged(name, it, team) },
                    modifier = Modifier.fillMaxWidth()
                )
                BotTeamDropdown(team, formatId) { onChanged(name, modelId, it) }
                OutlinedButton(onClick = onReset) {
                    Text("Reset to ${XDLauncherActivity.PRACTICE_DEFAULT_NAME}")
                }
            }
        }
    }
}

@Composable
private fun BattleStyleCard(
    modelOptions: List<BattleStyleBridge.StyleOption>,
    musicOptions: List<BattleStyleBridge.StyleOption>,
    venueOptions: List<BattleStyleBridge.StyleOption>,
    hostModelId: Int,
    guestModelId: Int,
    musicId: Int,
    venueId: Int,
    onHostModelChanged: (Int) -> Unit,
    onGuestModelChanged: (Int) -> Unit,
    onMusicChanged: (Int) -> Unit,
    onVenueChanged: (Int) -> Unit,
    formatId: Int,
    onFormatChanged: (Int) -> Unit,
    timerEnabled: Boolean,
    onTimerEnabledChanged: (Boolean) -> Unit,
    timerTurnSeconds: Int,
    onTimerTurnSecondsChanged: (Int) -> Unit,
    timerGameMinutes: Int,
    onTimerGameMinutesChanged: (Int) -> Unit
) {
    Card(
        colors = CardDefaults.cardColors(containerColor = XDColors.Panel),
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            Text(
                text = stringResource(R.string.xd_style_section_title),
                style = MaterialTheme.typography.titleMedium,
                fontWeight = FontWeight.SemiBold
            )
            // The one-tap battle FORMAT pick. Unlike everything below it is
            // NOT cosmetic: the room plays under it, Start checks both of the
            // host's parties against it, and guest submissions are gated
            // (shared core's FormatRules; the battle-time clauses in the hint
            // are enforced by the game's own pinned ruleset, not at these
            // gates). It therefore sits above the "Cosmetic only" hint, which
            // introduces the style dropdowns. The list, its order and the
            // names come from shared core; an unknown key value shows as
            // Free, matching how the core treats it (no enforcement, no clamp).
            val formats = remember {
                FormatBridge.selectableFormats().map { it to FormatBridge.displayName(it) }
            }
            val shownFormat =
                if (formats.any { it.first == formatId }) formatId else FormatBridge.FORMAT_FREE
            FormatDropdown(
                label = stringResource(R.string.xd_format_label),
                formats = formats,
                selectedId = shownFormat,
                fallbackId = FormatBridge.FORMAT_FREE,
                onSelected = onFormatChanged,
                modifier = Modifier.fillMaxWidth(),
                supportingText = run {
                    // The Hoenn shapes share their ruleset's hint plus the
                    // bring-6-pick-3 suffix; every other id has its own text.
                    val hoenn = stringResource(R.string.xd_format_hint_hoenn_suffix)
                    when (shownFormat) {
                        FormatBridge.FORMAT_ORRE_COLOSSEUM ->
                            stringResource(R.string.xd_format_hint_orre)
                        FormatBridge.FORMAT_ORRE_UNLIMITED ->
                            stringResource(R.string.xd_format_hint_unlimited)
                        FormatBridge.FORMAT_ORRE_LIMITED ->
                            stringResource(R.string.xd_format_hint_limited)
                        FormatBridge.FORMAT_HOENN_STADIUM ->
                            stringResource(R.string.xd_format_hint_hoenn_standard) + hoenn
                        FormatBridge.FORMAT_HOENN_UNLIMITED ->
                            stringResource(R.string.xd_format_hint_unlimited) + hoenn
                        FormatBridge.FORMAT_HOENN_LIMITED ->
                            stringResource(R.string.xd_format_hint_limited) + hoenn
                        FormatBridge.FORMAT_OU ->
                            stringResource(R.string.xd_format_hint_ou)
                        FormatBridge.FORMAT_DOUBLES_OU ->
                            stringResource(R.string.xd_format_hint_doubles_ou)
                        FormatBridge.FORMAT_REALGAM ->
                            stringResource(R.string.xd_format_hint_realgam)
                        FormatBridge.FORMAT_REALGAM_CLASSIC ->
                            stringResource(R.string.xd_format_hint_realgam_classic)
                        FormatBridge.FORMAT_PYRITE ->
                            stringResource(R.string.xd_format_hint_pyrite)
                        FormatBridge.FORMAT_PHENAC ->
                            stringResource(R.string.xd_format_hint_phenac)
                        FormatBridge.FORMAT_MULTI ->
                            stringResource(R.string.xd_format_hint_multi)
                        else -> stringResource(R.string.xd_format_hint_free)
                    }
                }
            )
            BattleTimerRow(
                enabled = FormatBridge.hasTeamRules(formatId),
                checked = timerEnabled,
                onCheckedChange = onTimerEnabledChanged,
                turnSeconds = timerTurnSeconds,
                onTurnSecondsChanged = onTimerTurnSecondsChanged,
                gameMinutes = timerGameMinutes,
                onGameMinutesChanged = onTimerGameMinutesChanged
            )
            Text(
                text = stringResource(R.string.xd_style_section_hint),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant
            )
            BattleStyleDropdown(
                label = stringResource(R.string.xd_style_your_model),
                options = modelOptions,
                selectedId = hostModelId,
                defaultLabel = stringResource(R.string.xd_style_game_default),
                onSelected = onHostModelChanged,
                modifier = Modifier.fillMaxWidth()
            )
            BattleStyleDropdown(
                label = stringResource(R.string.xd_style_guest_model),
                options = modelOptions,
                selectedId = guestModelId,
                defaultLabel = stringResource(R.string.xd_style_game_default),
                onSelected = onGuestModelChanged,
                modifier = Modifier.fillMaxWidth(),
                supportingText = stringResource(R.string.xd_style_guest_model_hint)
            )
            BattleStyleDropdown(
                label = stringResource(R.string.xd_style_music),
                options = musicOptions,
                selectedId = musicId,
                defaultLabel = stringResource(R.string.xd_style_game_default),
                onSelected = onMusicChanged,
                modifier = Modifier.fillMaxWidth()
            )
            BattleStyleDropdown(
                label = stringResource(R.string.xd_style_venue),
                options = venueOptions,
                selectedId = venueId,
                defaultLabel = stringResource(R.string.xd_style_game_default),
                onSelected = onVenueChanged,
                modifier = Modifier.fillMaxWidth()
            )
        }
    }
}

@Composable
private fun ReadinessCard(
    xdGameFound: Boolean,
    emeraldRomSet: Boolean,
    teamSavesReady: Boolean,
    controllerMapped: Boolean,
    biosLinkReady: Boolean,
    onPickXdFolder: () -> Unit,
    onPickGbaBios: () -> Unit,
    onPickEmeraldRom: () -> Unit,
    onOpenSettings: () -> Unit
) {
    Card(
        colors = CardDefaults.cardColors(containerColor = XDColors.Panel),
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text(
                text = "Checklist",
                style = MaterialTheme.typography.titleMedium,
                fontWeight = FontWeight.SemiBold
            )
            CheckRow(
                ok = xdGameFound,
                okText = "Pokémon XD found",
                missingText = "Pokémon XD not found — choose the folder with your ISO",
                fixLabel = "Choose folder…",
                onFix = onPickXdFolder
            )
            CheckRow(
                ok = emeraldRomSet,
                okText = "Emerald ROM configured",
                missingText = "Emerald ROM not set",
                fixLabel = "Choose ROM…",
                onFix = onPickEmeraldRom
            )
            CheckRow(
                ok = teamSavesReady,
                okText = "Team saves installed (XD requires progressed saves)",
                missingText = "Team saves install automatically once the Emerald ROM is set",
                fixLabel = "",
                onFix = null
            )
            CheckRow(
                ok = controllerMapped,
                okText = "Controller mapped",
                missingText = "No gamepad detected — connect one, or map manually",
                fixLabel = "Input settings…",
                onFix = onOpenSettings
            )
            CheckRow(
                ok = biosLinkReady,
                okText = "Official GBA BIOS configured",
                missingText = "Official GBA BIOS required — the game cannot detect the GBA without it",
                fixLabel = "Choose BIOS…",
                onFix = onPickGbaBios
            )
            CheckRow(
                ok = true,
                okText = "XD OU rules bundled",
                missingText = "",
                fixLabel = "",
                onFix = null
            )
        }
    }
}

/**
 * Which Gen 3 save each GBA socket boots from. The bundled team-editor save
 * stays the default; importing your own cartridge save is opt-in and per port
 * (the shared SaveImport core does the validation and the no-destruction
 * bookkeeping — see SaveImportBridge). The caption is a permanent fixture
 * rather than a popup because it is the one fact every importer must know
 * BEFORE picking a file: netplay shares only a rebuilt save carrying the
 * host's party and trainer identity (never the full import), and a joiner's
 * import never reaches the room at all — joiners submit their team instead.
 * Mirrors the desktop launcher's "Save Files" box (XDLauncherDialog).
 */
@Composable
private fun SaveFilesCard(
    port2: SaveSlotUiState?,
    port3: SaveSlotUiState?,
    message: String?,
    messageIsError: Boolean,
    onImport: (Int) -> Unit,
    onRestore: (Int) -> Unit
) {
    Card(
        colors = CardDefaults.cardColors(containerColor = XDColors.Panel),
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            Text(
                text = stringResource(R.string.xd_saves_section_title),
                style = MaterialTheme.typography.titleMedium,
                fontWeight = FontWeight.SemiBold
            )
            Text(
                text = stringResource(R.string.xd_saves_host_note),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant
            )
            SaveSlotRow(
                label = stringResource(R.string.xd_saves_port2_label),
                state = port2,
                deviceNumber = 1,
                onImport = onImport,
                onRestore = onRestore
            )
            SaveSlotRow(
                label = stringResource(R.string.xd_saves_port3_label),
                state = port3,
                deviceNumber = 2,
                onImport = onImport,
                onRestore = onRestore
            )
            if (message != null) {
                Text(
                    text = message,
                    style = MaterialTheme.typography.bodySmall,
                    color = if (messageIsError) {
                        MaterialTheme.colorScheme.error
                    } else {
                        MaterialTheme.colorScheme.primary
                    }
                )
            }
        }
    }
}

/**
 * One GBA socket in the Save Files card: label, live state line, and the
 * import/restore actions. [deviceNumber] is 1 (port 2) or 2 (port 3), the
 * same numbering as TeamRole.deviceNumber and the shared core. Both buttons
 * stay visible so the restore action is discoverable before any import; it
 * only enables once an import actually happened.
 */
@Composable
private fun SaveSlotRow(
    label: String,
    state: SaveSlotUiState?,
    deviceNumber: Int,
    onImport: (Int) -> Unit,
    onRestore: (Int) -> Unit
) {
    Column(modifier = Modifier.fillMaxWidth()) {
        Text(
            text = label,
            style = MaterialTheme.typography.bodyMedium,
            fontWeight = FontWeight.Medium
        )
        Text(
            text = state?.stateText ?: "",
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant
        )
        Row(verticalAlignment = Alignment.CenterVertically) {
            TextButton(
                onClick = { onImport(deviceNumber) },
                enabled = state != null,
                contentPadding = androidx.compose.foundation.layout.PaddingValues(0.dp)
            ) {
                Text(stringResource(R.string.xd_saves_import_button))
            }
            Spacer(Modifier.width(20.dp))
            TextButton(
                onClick = { onRestore(deviceNumber) },
                enabled = state?.restoreEnabled == true,
                contentPadding = androidx.compose.foundation.layout.PaddingValues(0.dp)
            ) {
                Text(stringResource(R.string.xd_saves_restore_button))
            }
        }
    }
}

@Composable
private fun CheckRow(
    ok: Boolean,
    okText: String,
    missingText: String,
    fixLabel: String,
    onFix: (() -> Unit)?
) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Icon(
            imageVector = if (ok) Icons.Default.Check else Icons.Default.Close,
            contentDescription = null,
            tint = if (ok) {
                MaterialTheme.colorScheme.primary
            } else {
                MaterialTheme.colorScheme.error
            },
            modifier = Modifier.size(20.dp)
        )
        Spacer(Modifier.width(10.dp))
        Column(modifier = Modifier.fillMaxWidth()) {
            Text(
                text = if (ok) okText else missingText,
                style = MaterialTheme.typography.bodyMedium
            )
            if (!ok && onFix != null) {
                TextButton(
                    onClick = onFix,
                    contentPadding = androidx.compose.foundation.layout.PaddingValues(0.dp)
                ) {
                    Text(fixLabel)
                }
            }
        }
    }
}

/**
 * Host's battle timer: one word of the same rules record the Format pins, so it
 * only exists where a record is pinned (enabled = a rules format is picked).
 * Values are committed only inside the game's own editable ranges; shared core
 * clamps again at emit time.
 */
@Composable
private fun BattleTimerRow(
    enabled: Boolean,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
    turnSeconds: Int,
    onTurnSecondsChanged: (Int) -> Unit,
    gameMinutes: Int,
    onGameMinutesChanged: (Int) -> Unit
) {
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Checkbox(
                checked = checked && enabled,
                onCheckedChange = onCheckedChange,
                enabled = enabled
            )
            Text(
                text = stringResource(R.string.xd_timer_label),
                style = MaterialTheme.typography.bodyLarge
            )
        }
        Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            NumberField(
                label = stringResource(R.string.xd_timer_turn_label),
                value = turnSeconds,
                range = 10..99,
                enabled = enabled && checked,
                onCommit = onTurnSecondsChanged,
                modifier = Modifier.weight(1f)
            )
            NumberField(
                label = stringResource(R.string.xd_timer_game_label),
                value = gameMinutes,
                range = 1..99,
                enabled = enabled && checked,
                onCommit = onGameMinutesChanged,
                modifier = Modifier.weight(1f)
            )
        }
        Text(
            text = stringResource(
                if (enabled) R.string.xd_timer_hint else R.string.xd_timer_hint_off
            ),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant
        )
    }
}

@Composable
private fun NumberField(
    label: String,
    value: Int,
    range: IntRange,
    enabled: Boolean,
    onCommit: (Int) -> Unit,
    modifier: Modifier
) {
    // Digits are held in the field while typed; only an in-range number is
    // committed, so a half-typed "6" never lands as a 6-second turn.
    var text by remember(value) { mutableStateOf(value.toString()) }
    OutlinedTextField(
        value = text,
        onValueChange = { typed ->
            text = typed.filter { it.isDigit() }.take(2)
            text.toIntOrNull()?.let { if (it in range) onCommit(it) }
        },
        label = { Text(label) },
        singleLine = true,
        enabled = enabled,
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
        modifier = modifier
    )
}
