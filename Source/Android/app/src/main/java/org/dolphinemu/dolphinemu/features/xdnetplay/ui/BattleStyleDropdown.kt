// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.features.xdnetplay.ui

import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.size
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExposedDropdownMenuAnchorType
import androidx.compose.material3.ExposedDropdownMenuBox
import androidx.compose.material3.ExposedDropdownMenuDefaults
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import org.dolphinemu.dolphinemu.R
import org.dolphinemu.dolphinemu.features.xdnetplay.BattleStyleBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.TeamsBridge

/**
 * One cosmetic battle-style selector: a dropdown over a BattleStyleBridge
 * table with a default entry (id 0 — "Game default" / "No preference") first.
 * Music/venue tables arrive tested-safe-first from native code and get an
 * "Experimental" divider at the first tier change. Model tables (the entries
 * carrying a non-null [BattleStyleBridge.StyleOption.hasPortrait]) get no tier
 * presentation — every model is field-proven in battle — but models without a
 * pre-rendered bust are labeled "(no portrait)".
 *
 * Purely cosmetic choices, so the picker never blocks anything: an id that is
 * no longer in the table (say, after an update) just renders as the default
 * label until the user picks again.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun BattleStyleDropdown(
    label: String,
    options: List<BattleStyleBridge.StyleOption>,
    selectedId: Int,
    defaultLabel: String,
    onSelected: (Int) -> Unit,
    modifier: Modifier = Modifier,
    supportingText: String? = null,
    enabled: Boolean = true,
    description: String? = null,
) {
    var expanded by remember { mutableStateOf(false) }
    val selectedName = options.firstOrNull { it.id == selectedId }?.let { optionLabel(it) }
        ?: defaultLabel

    ExposedDropdownMenuBox(
        expanded = expanded,
        onExpandedChange = { expanded = enabled && it },
        modifier = modifier,
    ) {
        OutlinedTextField(
            value = selectedName,
            onValueChange = {},
            readOnly = true,
            enabled = enabled,
            singleLine = true,
            leadingIcon = TeamsBridge.trainerFace(faceId(options, selectedId))?.let {
                { Image(it, contentDescription = null, modifier = Modifier.size(64.dp, 48.dp)) }
            },
            label = { Text(label) },
            supportingText = supportingText?.let { { Text(it) } },
            trailingIcon = { ExposedDropdownMenuDefaults.TrailingIcon(expanded) },
            modifier = Modifier
                .menuAnchor(ExposedDropdownMenuAnchorType.PrimaryNotEditable)
                .fillMaxWidth()
                .semantics {
                    if (description != null) contentDescription = "$description, $selectedName"
                }
        )

        ExposedDropdownMenu(
            expanded = expanded,
            onDismissRequest = { expanded = false },
        ) {
            DropdownMenuItem(
                text = { Text(defaultLabel) },
                onClick = {
                    onSelected(0)
                    expanded = false
                },
                contentPadding = ExposedDropdownMenuDefaults.ItemContentPadding,
            )
            var dividerShown = false
            options.forEach { option ->
                // The tier divider is music/venue-only: model entries carry a
                // portrait flag instead (hasPortrait != null) and present that
                // via their "(no portrait)" label, never a tier.
                if (option.experimental && option.hasPortrait == null && !dividerShown) {
                    dividerShown = true
                    HorizontalDivider()
                    DropdownMenuItem(
                        text = {
                            Text(
                                text = stringResource(R.string.xd_style_experimental),
                                style = MaterialTheme.typography.labelMedium,
                                color = MaterialTheme.colorScheme.onSurfaceVariant
                            )
                        },
                        onClick = {},
                        enabled = false,
                        contentPadding = ExposedDropdownMenuDefaults.ItemContentPadding,
                    )
                }
                DropdownMenuItem(
                    text = { Text(optionLabel(option)) },
                    leadingIcon = option.hasPortrait?.let {
                        {
                            Box(Modifier.size(112.dp, 84.dp)) {
                                TeamsBridge.trainerFace(option.id)?.let { face ->
                                    Image(face, contentDescription = null, modifier = Modifier.fillMaxSize())
                                }
                            }
                        }
                    },
                    onClick = {
                        onSelected(option.id)
                        expanded = false
                    },
                    contentPadding = ExposedDropdownMenuDefaults.ItemContentPadding,
                )
            }
        }
    }
}

/** [id] in a model table, 0 in the music and location tables, which have no pictures. */
private fun faceId(options: List<BattleStyleBridge.StyleOption>, id: Int): Int =
    options.firstOrNull { it.id == id && it.hasPortrait == true }?.id ?: 0

/** Display label for one option: the plain name, or "name (no portrait)" for
 *  a model the game ships no pre-battle bust for. */
@Composable
private fun optionLabel(option: BattleStyleBridge.StyleOption): String =
    if (option.hasPortrait == false) {
        stringResource(R.string.xd_style_no_portrait_suffix, option.name)
    } else {
        option.name
    }

/**
 * The battle Format picker: [formats] (id to name) in the order given, which
 * is shared core's order (FormatBridge.selectableFormats, Free last), with no
 * "default" entry up front. An id the list does not carry shows as
 * [fallbackId]'s name (Free), which is how shared core treats it.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun FormatDropdown(
    label: String,
    formats: List<Pair<Int, String>>,
    selectedId: Int,
    fallbackId: Int,
    onSelected: (Int) -> Unit,
    modifier: Modifier = Modifier,
    supportingText: String? = null,
    description: String? = null,
) {
    var expanded by remember { mutableStateOf(false) }
    val selectedName = (formats.firstOrNull { it.first == selectedId }
        ?: formats.firstOrNull { it.first == fallbackId })?.second.orEmpty()

    ExposedDropdownMenuBox(
        expanded = expanded,
        onExpandedChange = { expanded = it },
        modifier = modifier,
    ) {
        OutlinedTextField(
            value = selectedName,
            onValueChange = {},
            readOnly = true,
            singleLine = true,
            label = { Text(label) },
            supportingText = supportingText?.let { { Text(it) } },
            trailingIcon = { ExposedDropdownMenuDefaults.TrailingIcon(expanded) },
            modifier = Modifier
                .menuAnchor(ExposedDropdownMenuAnchorType.PrimaryNotEditable)
                .fillMaxWidth()
                .semantics {
                    if (description != null) contentDescription = "$description, $selectedName"
                }
        )

        ExposedDropdownMenu(
            expanded = expanded,
            onDismissRequest = { expanded = false },
        ) {
            formats.forEach { (id, name) ->
                DropdownMenuItem(
                    text = { Text(name) },
                    onClick = {
                        onSelected(id)
                        expanded = false
                    },
                    contentPadding = ExposedDropdownMenuDefaults.ItemContentPadding,
                )
            }
        }
    }
}
