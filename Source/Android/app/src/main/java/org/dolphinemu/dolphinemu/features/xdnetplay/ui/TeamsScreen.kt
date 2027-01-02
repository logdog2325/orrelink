// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.features.xdnetplay.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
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
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.dolphinemu.dolphinemu.features.xdnetplay.FormatBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.SaveImportBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.TeamsBridge

/**
 * One entry of the list: a team the player saved, or ([author] set) a bundled sample.
 * [rulesFormat] is the format it is judged by: the current one, or for a sample team from the
 * list of another format the format it was made for.
 */
private data class ListedTeam(
    val name: String,
    val text: String,
    val rulesFormat: Int,
    val author: String? = null,
    val source: String = "",
    /** The forum thread of a sample team's list, "" for none. */
    val thread: String = ""
) {
    val key get() = (if (author == null) "own:" else "sample:") + name
}

/** The player's saved teams and the sample teams, with the chosen one beside the list. */
@Composable
fun TeamsPage(formatId: Int, onUseTeam: (String) -> Unit, onOpenSaves: () -> Unit) {
    var saved by remember { mutableStateOf(SaveImportBridge.listSavedTeams()) }
    // One list of sample teams at a time: the format's own until the player picks another, and
    // again after a change of format.
    val ownList = TeamsBridge.sampleTeamsFormat(formatId)
    var shownList by remember(formatId) { mutableStateOf(ownList) }
    // The lists that hold teams, and the one on show.
    val lists = remember(shownList) {
        TeamsBridge.sampleTeamFormats.filter {
            it == shownList || TeamsBridge.sampleTeams(it).isNotEmpty()
        }
    }
    val teams = remember(saved, formatId, shownList) {
        val thread = TeamsBridge.sampleTeamsThread(shownList)
        val sampleRules = if (shownList == ownList) formatId else shownList
        saved.map { ListedTeam(it, SaveImportBridge.loadSavedTeam(it), formatId) } +
            TeamsBridge.sampleTeams(shownList).map {
                ListedTeam(it.name, it.text, sampleRules, it.author, it.source, thread)
            }
    }
    var selectedKey by rememberSaveable { mutableStateOf<String?>(null) }
    val selected = teams.find { it.key == selectedKey }
    var editing by remember { mutableStateOf<ListedTeam?>(null) }
    var deleting by remember { mutableStateOf<ListedTeam?>(null) }

    BoxWithConstraints {
        val wide = maxWidth >= 640.dp
        val list = @Composable { modifier: Modifier ->
            TeamList(
                teams = teams,
                selectedKey = selectedKey,
                lists = lists,
                shownList = shownList,
                onShowList = { shownList = it },
                onSelect = { selectedKey = if (!wide && selectedKey == it.key) null else it.key },
                onNew = { editing = ListedTeam("", "", formatId) },
                onOpenSaves = onOpenSaves,
                modifier = modifier,
                below = { team ->
                    if (!wide && team.key == selectedKey) {
                        TeamPanel(
                            team, onUseTeam,
                            onEdit = { editing = team }, onDelete = { deleting = team }
                        )
                    }
                }
            )
        }
        if (wide) {
            Row(horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                list(Modifier.weight(0.58f).fillMaxHeight())
                Column(
                    Modifier.weight(0.42f).fillMaxHeight().verticalScroll(rememberScrollState())
                ) {
                    if (selected != null) {
                        TeamPanel(
                            selected, onUseTeam,
                            onEdit = { editing = selected }, onDelete = { deleting = selected }
                        )
                    } else {
                        SeaPanel("Teams") {
                            Text("Pick a team to see it.", color = XDColors.TextDim)
                        }
                    }
                }
            }
        } else {
            list(Modifier.fillMaxWidth())
        }
    }

    editing?.let { team ->
        TeamTextDialog(
            team = team,
            taken = saved,
            onDismiss = { editing = null },
            onSaved = { name ->
                editing = null
                saved = SaveImportBridge.listSavedTeams()
                selectedKey = "own:$name"
            }
        )
    }
    deleting?.let { team ->
        AlertDialog(
            onDismissRequest = { deleting = null },
            title = { Text("Delete ${team.name}?") },
            confirmButton = {
                TextButton(onClick = {
                    SaveImportBridge.deleteSavedTeam(team.name)
                    deleting = null
                    selectedKey = null
                    saved = SaveImportBridge.listSavedTeams()
                }) { Text("Delete") }
            },
            dismissButton = { TextButton(onClick = { deleting = null }) { Text("Cancel") } }
        )
    }
}

@Composable
private fun TeamList(
    teams: List<ListedTeam>,
    selectedKey: String?,
    lists: List<Int>,
    shownList: Int,
    onShowList: (Int) -> Unit,
    onSelect: (ListedTeam) -> Unit,
    onNew: () -> Unit,
    onOpenSaves: () -> Unit,
    modifier: Modifier,
    below: @Composable (ListedTeam) -> Unit
) {
    val own = teams.filter { it.author == null }
    val samples = teams.filter { it.author != null }
    val shownName = FormatBridge.displayName(shownList)
    LazyColumn(modifier, verticalArrangement = Arrangement.spacedBy(7.dp)) {
        item {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedButton(onClick = onNew) { Text("New team") }
                OutlinedButton(onClick = onOpenSaves) { Text("GBA saves") }
            }
        }
        item { Text("My teams", color = XDColors.TextDim, fontSize = 14.sp) }
        if (own.isEmpty()) {
            item { Text("None yet. Tap New team, or edit a sample team.", fontSize = 14.sp) }
        }
        items(own, key = { it.key }) { team ->
            TeamRow(team, team.key == selectedKey, onSelect)
            below(team)
        }
        // No heading over a list that holds nothing, unless there is another list to go to.
        if (lists.size > 1) {
            item {
                FormatDropdown(
                    label = "Sample teams for",
                    formats = lists.map { it to FormatBridge.displayName(it) },
                    selectedId = shownList,
                    fallbackId = shownList,
                    onSelected = onShowList,
                    modifier = Modifier.fillMaxWidth()
                )
            }
            if (samples.isEmpty()) {
                item { Text("None for $shownName.", fontSize = 14.sp) }
            }
        } else if (samples.isNotEmpty()) {
            item {
                Text("Sample teams for $shownName", color = XDColors.TextDim, fontSize = 14.sp)
            }
        }
        items(samples, key = { it.key }) { team ->
            TeamRow(team, team.key == selectedKey, onSelect)
            below(team)
        }
    }
}

@Composable
private fun TeamRow(
    team: ListedTeam,
    selected: Boolean,
    onSelect: (ListedTeam) -> Unit
) {
    val formatId = team.rulesFormat
    val view = remember(team.text, formatId) { TeamsBridge.describe(team.text, formatId) }
    MenuRow(
        title = team.name,
        detail = team.author?.let { "by $it" } ?: "${view.mons.size} Pokémon",
        onClick = { onSelect(team) },
        selected = selected
    ) {
        view.mons.forEach { MonSprite(it.species, 32.dp, icon = true) }
        if (view.hasRules) {
            Text(
                text = if (view.allowed) "  ✓" else "  ✕",
                color = if (view.allowed) XDColors.Good else XDColors.Bad,
                fontSize = 18.sp,
                fontWeight = FontWeight.Bold
            )
        }
    }
}

@Composable
private fun RuleLine(view: TeamsBridge.Team, formatId: Int) {
    if (!view.hasRules) return
    Text(
        text = if (view.allowed) "Allowed in ${FormatBridge.displayName(formatId)}" else view.reason,
        color = if (view.allowed) XDColors.Good else XDColors.Bad,
        fontSize = 14.sp
    )
}

@Composable
private fun TeamPanel(
    team: ListedTeam,
    onUseTeam: (String) -> Unit,
    onEdit: () -> Unit,
    onDelete: () -> Unit
) {
    val formatId = team.rulesFormat
    val view = remember(team.text, formatId) { TeamsBridge.describe(team.text, formatId) }
    val links = LocalUriHandler.current
    SeaPanel(team.name) {
        RuleLine(view, formatId)
        if (team.author != null) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text("by ${team.author}", color = XDColors.TextDim, fontSize = 14.sp)
                // A device without a browser throws here.
                if (team.thread.isNotEmpty()) {
                    TextButton(onClick = { runCatching { links.openUri(team.thread) } }) {
                        Text(if ("smogon.com" in team.thread) "Smogon thread" else "Source page")
                    }
                }
                if (team.source.isNotEmpty()) {
                    TextButton(onClick = { runCatching { links.openUri(team.source) } }) {
                        Text("Original")
                    }
                }
            }
        }
        view.mons.forEach { mon ->
            Row(Modifier.padding(vertical = 3.dp), verticalAlignment = Alignment.CenterVertically) {
                MonSprite(mon.species, 56.dp)
                Spacer(Modifier.width(10.dp))
                Column {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(mon.name, fontWeight = FontWeight.Bold, fontSize = 15.sp)
                        Spacer(Modifier.width(8.dp))
                        TypePlates(mon.types)
                    }
                    Text(
                        listOf(mon.item, mon.ability, mon.nature).filter { it.isNotEmpty() }
                            .joinToString(", "),
                        color = XDColors.TextDim, fontSize = 13.sp
                    )
                    Text(mon.moves.joinToString(", "), fontSize = 13.sp)
                }
            }
        }
        Row(
            Modifier.padding(top = 8.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Button(
                onClick = { onUseTeam(team.text) },
                enabled = view.mons.isNotEmpty(),
                colors = ButtonDefaults.buttonColors(
                    containerColor = XDColors.Accent,
                    contentColor = XDColors.TextPrimary
                )
            ) { Text("Use this team") }
            OutlinedButton(onClick = onEdit) { Text("Edit") }
            if (team.author == null) TextButton(onClick = onDelete) { Text("Delete") }
        }
    }
}

/**
 * Takes a team's Showdown text for a bot and saves it under a name of its own, which goes to
 * [onSubmitted].
 */
@Composable
fun SubmitTeamDialog(formatId: Int, onDismiss: () -> Unit, onSubmitted: (String) -> Unit) {
    // A sample team of the same name would be played instead.
    val taken = remember(formatId) {
        SaveImportBridge.listSavedTeams() + TeamsBridge.sampleTeams(formatId).map { it.name }
    }
    val name = remember(taken) {
        generateSequence(1) { it + 1 }
            .map { if (it == 1) "Submitted team" else "Submitted team $it" }
            .first { name -> taken.none { it.equals(name, ignoreCase = true) } }
    }
    TeamTextDialog(ListedTeam(name, "", formatId), taken, onDismiss, onSubmitted, submits = true)
}

@Composable
private fun TeamTextDialog(
    team: ListedTeam,
    taken: List<String>,
    onDismiss: () -> Unit,
    onSaved: (String) -> Unit,
    submits: Boolean = false
) {
    val formatId = team.rulesFormat
    var name by rememberSaveable { mutableStateOf(team.name) }
    var text by rememberSaveable { mutableStateOf(team.text) }
    var failed by remember { mutableStateOf(false) }
    val view = remember(text, formatId) { TeamsBridge.describe(text, formatId) }
    val isTaken = taken.any { it.equals(name.trim(), ignoreCase = true) }
    val replaces = !submits && isTaken && !(team.author == null && name.trim() == team.name)
    AlertDialog(
        onDismissRequest = onDismiss,
        title = {
            Text(
                when {
                    submits -> "Submit team"
                    team.text.isEmpty() -> "New team"
                    else -> "Edit team"
                }
            )
        },
        text = {
            Column(
                Modifier.verticalScroll(rememberScrollState()),
                verticalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                OutlinedTextField(
                    value = name,
                    onValueChange = { name = it.take(40) },
                    label = { Text("Team name") },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth()
                )
                OutlinedTextField(
                    value = text,
                    onValueChange = { text = it },
                    label = { Text("Showdown text") },
                    modifier = Modifier.fillMaxWidth().heightIn(min = 160.dp, max = 320.dp)
                )
                Text("${view.mons.size} of 6 Pokémon", color = XDColors.TextDim, fontSize = 13.sp)
                if (view.mons.isNotEmpty()) RuleLine(view, formatId)
                if (team.author != null) {
                    Text("Saving makes your own copy.", color = XDColors.TextDim, fontSize = 13.sp)
                }
                if (replaces) {
                    Text("Replaces your team of that name.", color = XDColors.Warning, fontSize = 13.sp)
                }
                if (submits && isTaken) {
                    Text("There is a team of that name.", color = XDColors.Bad, fontSize = 13.sp)
                }
                if (failed) Text("Could not save the team.", color = XDColors.Bad, fontSize = 13.sp)
            }
        },
        confirmButton = {
            TextButton(
                onClick = {
                    // Submitted teams play at level 100, which a set without a level line has. The
                    // formats XD itself holds to level 50 would refuse them.
                    val stored = SaveImportBridge.saveTeam(
                        name.trim(),
                        if (submits && FormatBridge.fixedLevel(formatId) != 50) {
                            text.replace(Regex("(?im)^[ \\t]*level:.*(\\r?\\n)?"), "")
                        } else {
                            text
                        }
                    )
                    if (stored.isEmpty()) failed = true else onSaved(stored)
                },
                enabled = name.isNotBlank() && text.isNotBlank() &&
                    (!submits || (!isTaken && view.mons.isNotEmpty()))
            ) { Text(if (submits) "Submit" else "Save") }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } }
    )
}
