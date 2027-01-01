// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.features.xdnetplay.ui

import android.content.res.AssetManager
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.Font
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.dolphinemu.dolphinemu.features.xdnetplay.TeamsBridge

/**
 * OrreLink's colours, the same set as on the desktop (DolphinQt/XDNetplay/OrreStyle.h): dark indigo
 * with violet rows and panels.
 */
object XDColors {
    val BgTop = Color(0xFF0E0A26)
    val BgBottom = Color(0xFF2C1E70)
    val Panel = Color(0xC7080618)
    val PanelSolid = Color(0xFF1A1240)
    val PanelLight = Color(0xFF4A3DA8)
    val Row = Color(0x9E3A2F8C)
    val RowSelected = Color(0xFF5A45C4)
    val Outline = Color(0x70C4B8FF)
    /** Fills only; text on it is white. As a text colour use [TextAccent]. */
    val Accent = Color(0xFF6C52E8)
    val TextPrimary = Color(0xFFFFFFFF)
    val TextDim = Color(0xFFC4B8FF)
    val TextAccent = Color(0xFFDAD2FF)
    val Good = Color(0xFF6FE08C)
    val Bad = Color(0xFFFF8C8C)
    val Warning = Color(0xFFFFD070)
    val Shiny = Color(0xFFFFD800)
    val ChipText = Color(0xFFFFFFFF)
    val TypePlate = Color(0xFF120C33)

    private val types = mapOf(
        "Normal" to 0xFFDDD8C4, "Fighting" to 0xFFFF9A82, "Flying" to 0xFFB5C4FF,
        "Poison" to 0xFFE29AF0, "Ground" to 0xFFEBC97C, "Rock" to 0xFFD9C48A,
        "Bug" to 0xFFC3DB5E, "Ghost" to 0xFFBEA6F0, "Steel" to 0xFFC9CCE0,
        "Fire" to 0xFFFFA65C, "Water" to 0xFF7DB4FF, "Grass" to 0xFF86DD84,
        "Electric" to 0xFFFFD95A, "Psychic" to 0xFFFF8FB6, "Ice" to 0xFF9FE3EE,
        "Dragon" to 0xFFA99BFF, "Dark" to 0xFFD3BDAD
    )

    fun type(name: String): Color = types[name]?.let { Color(it) } ?: TextPrimary
}

private val OrreColorScheme = darkColorScheme(
    primary = Color(0xFFB9AAFF),
    onPrimary = Color(0xFF1A1048),
    primaryContainer = XDColors.Accent,
    onPrimaryContainer = Color.White,
    secondary = XDColors.TextDim,
    onSecondary = Color(0xFF1A1048),
    secondaryContainer = Color(0xFF3A2F8C),
    onSecondaryContainer = Color.White,
    tertiary = XDColors.Good,
    onTertiary = Color(0xFF06280F),
    background = XDColors.BgTop,
    onBackground = Color.White,
    surface = Color(0xFF130D33),
    onSurface = Color.White,
    surfaceVariant = Color(0xFF241A5C),
    onSurfaceVariant = XDColors.TextDim,
    surfaceContainerLowest = Color(0xFF0B0820),
    surfaceContainerLow = Color(0xFF17103C),
    surfaceContainer = Color(0xFF1A1240),
    surfaceContainerHigh = Color(0xFF20174E),
    surfaceContainerHighest = Color(0xFF281D60),
    error = XDColors.Bad,
    onError = Color(0xFF3A0505),
    outline = Color(0xFF8D7FD6),
    outlineVariant = Color(0xFF43378C)
)

/** OrreLink's own screens. Dolphin's settings keep the theme the player chose. */
@Composable
fun OrreTheme(content: @Composable () -> Unit) {
    val assets = LocalContext.current.assets
    val typography = remember(assets) { figtreeTypography(assets) }
    MaterialTheme(colorScheme = OrreColorScheme, typography = typography, content = content)
}

private fun figtreeTypography(assets: AssetManager): Typography {
    val family = FontFamily(
        Font("Sys/XDNetplay/Look/Figtree-Regular.ttf", assets, FontWeight.Normal),
        Font("Sys/XDNetplay/Look/Figtree-Bold.ttf", assets, FontWeight.Bold)
    )
    return with(Typography()) {
        copy(
            displayLarge = displayLarge.copy(fontFamily = family),
            displayMedium = displayMedium.copy(fontFamily = family),
            displaySmall = displaySmall.copy(fontFamily = family),
            headlineLarge = headlineLarge.copy(fontFamily = family),
            headlineMedium = headlineMedium.copy(fontFamily = family),
            headlineSmall = headlineSmall.copy(fontFamily = family),
            titleLarge = titleLarge.copy(fontFamily = family),
            titleMedium = titleMedium.copy(fontFamily = family),
            titleSmall = titleSmall.copy(fontFamily = family),
            bodyLarge = bodyLarge.copy(fontFamily = family),
            bodyMedium = bodyMedium.copy(fontFamily = family),
            bodySmall = bodySmall.copy(fontFamily = family),
            labelLarge = labelLarge.copy(fontFamily = family),
            labelMedium = labelMedium.copy(fontFamily = family),
            labelSmall = labelSmall.copy(fontFamily = family)
        )
    }
}

/** The gradient with its soft glows and the floor grid in the lower third. */
@Composable
fun SeaBackground(content: @Composable () -> Unit) {
    CompositionLocalProvider(LocalContentColor provides XDColors.TextPrimary) {
        Box(
            modifier = Modifier
                .fillMaxSize()
                .drawBehind {
                    drawRect(Brush.verticalGradient(listOf(XDColors.BgTop, XDColors.BgBottom)))
                    val glow = Color(0x40705AE6)
                    for ((x, y, r) in listOf(Triple(0.82f, 0.06f, 0.5f), Triple(0.3f, 0.7f, 0.5f))) {
                        val center = Offset(size.width * x, size.height * y)
                        val radius = size.maxDimension * r
                        drawCircle(
                            Brush.radialGradient(listOf(glow, Color.Transparent), center, radius),
                            radius, center
                        )
                    }
                    val line = Color(0x1AC4B8FF)
                    val horizon = size.height * 0.66f
                    val floor = size.height - horizon
                    for (i in 0..7) {
                        val depth = i / 7f
                        val y = horizon + floor * depth * depth
                        drawLine(line, Offset(0f, y), Offset(size.width, y))
                    }
                    for (i in -8..8) {
                        drawLine(
                            line,
                            Offset(size.width * (0.5f + i * 0.055f), horizon),
                            Offset(size.width * (0.5f + i * 0.17f), size.height)
                        )
                    }
                }
        ) {
            content()
        }
    }
}

/**
 * A dark panel with a heading over a thin line.
 */
@Composable
fun SeaPanel(
    title: String?,
    modifier: Modifier = Modifier,
    content: @Composable ColumnScope.() -> Unit
) {
    Column(
        modifier = modifier
            .fillMaxWidth()
            .background(XDColors.Panel, RoundedCornerShape(14.dp))
            .border(1.dp, XDColors.Outline, RoundedCornerShape(14.dp))
            .padding(horizontal = 16.dp, vertical = 12.dp)
    ) {
        if (title != null) {
            Text(title, color = XDColors.TextPrimary, fontSize = 17.sp, fontWeight = FontWeight.Bold)
            HorizontalDivider(Modifier.padding(vertical = 8.dp), color = XDColors.Outline)
        }
        content()
    }
}

/** A row of a menu: a title, a line under it, and whatever belongs at its right end. */
@Composable
fun MenuRow(
    title: String,
    detail: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    selected: Boolean = false,
    enabled: Boolean = true,
    leading: (@Composable () -> Unit)? = null,
    trailing: (@Composable RowScope.() -> Unit)? = null
) {
    val shape = RoundedCornerShape(12.dp)
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = modifier
            .fillMaxWidth()
            .heightIn(min = 56.dp)
            .alpha(if (enabled) 1f else 0.5f)
            .background(if (selected) XDColors.RowSelected else XDColors.Row, shape)
            .border(1.dp, if (selected) Color(0xFFCFC6FF) else Color.Transparent, shape)
            .clip(shape)
            .clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 8.dp)
    ) {
        if (leading != null) {
            leading()
            Spacer(Modifier.width(10.dp))
        }
        Column(Modifier.weight(1f)) {
            Text(title, color = XDColors.TextPrimary, fontSize = 16.sp, fontWeight = FontWeight.Bold)
            if (detail.isNotEmpty()) Text(detail, color = XDColors.TextDim, fontSize = 13.sp)
        }
        if (trailing != null) trailing()
    }
}

/** A Pokémon's picture or menu icon from the player's ROM; empty space of the same size without one. */
@Composable
fun MonSprite(species: Int, size: Dp, icon: Boolean = false) {
    val sprite = remember(species, icon) { TeamsBridge.sprite(species, icon) }
    if (sprite == null) {
        Spacer(Modifier.size(size))
    } else {
        Image(
            bitmap = sprite.image,
            contentDescription = null,
            filterQuality = FilterQuality.None,
            modifier = Modifier.size(size)
        )
    }
}

@Composable
fun TypePlates(types: List<String>) {
    Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
        types.forEach {
            Text(
                text = it,
                color = XDColors.type(it),
                fontSize = 12.sp,
                fontWeight = FontWeight.Bold,
                modifier = Modifier
                    .background(XDColors.TypePlate, RoundedCornerShape(5.dp))
                    .padding(horizontal = 6.dp, vertical = 1.dp)
            )
        }
    }
}
