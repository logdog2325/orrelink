// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.features.xdnetplay.ui

import android.app.Presentation
import android.os.Bundle
import android.view.Display
import android.view.View
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.ComposeView
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.setViewTreeLifecycleOwner
import androidx.savedstate.setViewTreeSavedStateRegistryOwner
import org.dolphinemu.dolphinemu.features.dualscreen.ExternalDisplayManager
import org.dolphinemu.dolphinemu.features.settings.model.BooleanSetting
import org.dolphinemu.dolphinemu.features.settings.model.IntSetting
import org.dolphinemu.dolphinemu.features.xdnetplay.BattleStyleBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.SaveImportBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.TeamsBridge

/**
 * Both teams of "Watch a battle" side by side, for the second screen: while they are chosen and
 * during the battle. A random team shows once the battle has picked it.
 */
@Composable
private fun WatchTeamsScreen(setup: WatchSetup, formatId: Int) {
    OrreTheme {
        SeaBackground {
            Row(
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier.fillMaxSize().padding(10.dp)
            ) {
                // The names shared core gives the two (WatchBattle::NAMES).
                val side = Modifier.weight(1f).fillMaxHeight()
                WatchedTeam("CHOBOT", setup.model1, setup.team1, formatId, side)
                WatchedTeam("CHOBOT2", setup.model2, setup.team2, formatId, side)
            }
        }
    }
}

@Composable
private fun WatchedTeam(
    name: String,
    modelId: Int,
    team: String,
    formatId: Int,
    modifier: Modifier
) {
    // Found as shared core finds it: a sample team of this format first, then a saved team. Anything
    // else is played as a random one.
    val mons = remember(team, formatId) {
        val text = TeamsBridge.sampleTeams(formatId).find { it.name == team }?.text
            ?: if (team in SaveImportBridge.listSavedTeams()) {
                SaveImportBridge.loadSavedTeam(team)
            } else {
                ""
            }
        if (team.isEmpty() || text.isEmpty()) emptyList()
        else TeamsBridge.describe(text, formatId).mons
    }
    SeaPanel(null, modifier) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            TeamsBridge.trainerFace(modelId)?.let {
                Image(it, contentDescription = null, modifier = Modifier.size(80.dp, 60.dp))
                Spacer(Modifier.width(8.dp))
            }
            Column {
                Text(name, fontSize = 17.sp, fontWeight = FontWeight.Bold)
                Text(
                    text = if (mons.isEmpty()) "Random sample team" else team,
                    color = XDColors.TextDim,
                    fontSize = 13.sp,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis
                )
            }
        }
        mons.forEach { mon ->
            Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.weight(1f)) {
                MonSprite(mon.species, 52.dp)
                Spacer(Modifier.width(8.dp))
                Column {
                    Text(mon.name, fontSize = 15.sp, fontWeight = FontWeight.Bold, maxLines = 1)
                    Text(
                        mon.item, color = XDColors.TextDim, fontSize = 12.sp, maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                }
            }
        }
    }
}

/** The view of a window of its own, which has none of the activity's owners that Compose needs. */
private fun Presentation.composeView(
    activity: ComponentActivity,
    content: @Composable () -> Unit
): View {
    window?.decorView?.let {
        it.setViewTreeLifecycleOwner(activity)
        it.setViewTreeSavedStateRegistryOwner(activity)
    }
    return ComposeView(context).apply { setContent(content) }
}

/** The teams of the running watched battle, or null when there is none. */
fun Presentation.watchedTeamsView(activity: ComponentActivity): View? {
    val teams = BattleStyleBridge.watchedTeams() ?: return null
    val setup = WatchSetup(
        team1 = teams.first,
        team2 = teams.second,
        model1 = IntSetting.MAIN_XD_WATCH_MODEL_1.int,
        model2 = IntSetting.MAIN_XD_WATCH_MODEL_2.int
    )
    val formatId = IntSetting.MAIN_XD_FORMAT.int
    return composeView(activity) { WatchTeamsScreen(setup, formatId) }
}

private class WatchTeamsPresentation(
    private val activity: ComponentActivity,
    display: Display,
    private val content: @Composable () -> Unit
) : Presentation(activity, display) {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Only a picture: the controller stays with the menu on the main screen.
        window?.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE)
        setContentView(composeView(activity, content))
    }
}

/** Shows the chosen teams on the second screen, if there is one, as long as this is on the page. */
@Composable
fun WatchTeamsOnSecondScreen(setup: WatchSetup, formatId: Int) {
    val activity = LocalContext.current as? ComponentActivity ?: return
    val shownSetup by rememberUpdatedState(setup)
    val shownFormat by rememberUpdatedState(formatId)
    DisposableEffect(activity) {
        var presentation: Presentation? = null
        fun hide() {
            presentation?.dismiss()
            presentation = null
        }
        // Adding the observer replays the events up to now, so this also shows it at once.
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME) {
                hide()
                val display = ExternalDisplayManager.presentationDisplay(activity)
                if (display != null && BooleanSetting.MAIN_DUAL_SCREEN_EXTERNAL_DISPLAY.boolean) {
                    val shown = WatchTeamsPresentation(activity, display) {
                        WatchTeamsScreen(shownSetup, shownFormat)
                    }
                    try {
                        shown.show()
                        presentation = shown
                    } catch (_: WindowManager.InvalidDisplayException) {
                        // The display went away in between.
                    }
                }
            } else if (event == Lifecycle.Event.ON_PAUSE) {
                // The battle puts its own there.
                hide()
            }
        }
        activity.lifecycle.addObserver(observer)
        onDispose {
            activity.lifecycle.removeObserver(observer)
            hide()
        }
    }
}
