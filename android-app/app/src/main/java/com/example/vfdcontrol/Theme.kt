package com.example.vfdcontrol

import androidx.compose.material3.darkColorScheme
import androidx.compose.ui.graphics.Color

// The app's colours: dark gray rather than black, with bright text, so it reads well on a tablet in
// a lit shop. The web page (web_ui.h) uses the same palette.

/** Secondary text (hints, captions, labels): light gray that still stands out on the dark gray. */
val TextMuted = Color(0xFFD2D5DA)

/** Background of read-only text boxes such as the log, a little darker than the page. */
val InsetBackground = Color(0xFF202327)

val VfdColors = darkColorScheme(
    primary = Color(0xFF8CC4FF),
    onPrimary = Color(0xFF0B2239),
    primaryContainer = Color(0xFF1F4C78),
    onPrimaryContainer = Color.White,
    secondary = Color(0xFFB8C4CE),
    onSecondary = Color(0xFF1B2329),
    secondaryContainer = Color(0xFF4B5662),
    onSecondaryContainer = Color.White,
    tertiary = Color(0xFF9FD8A8),
    onTertiary = Color(0xFF0E2A14),
    background = Color(0xFF2C2F34),
    onBackground = Color.White,
    surface = Color(0xFF2C2F34),
    onSurface = Color.White,
    surfaceVariant = Color(0xFF3C4047),
    onSurfaceVariant = Color(0xFFE4E6EA),
    surfaceTint = Color(0xFF8CC4FF),
    surfaceBright = Color(0xFF4A4F56),
    surfaceDim = Color(0xFF24272B),
    surfaceContainerLowest = Color(0xFF24272B),
    surfaceContainerLow = Color(0xFF303338),
    surfaceContainer = Color(0xFF35393E),
    surfaceContainerHigh = Color(0xFF3D4147),
    surfaceContainerHighest = Color(0xFF464A51),
    inverseSurface = Color(0xFFECEEF1),
    inverseOnSurface = Color(0xFF2C2F34),
    inversePrimary = Color(0xFF1F5F9E),
    outline = Color(0xFFB6BBC2),
    outlineVariant = Color(0xFF5B6068),
    error = Color(0xFFFF8A80),
    onError = Color(0xFF3B0A0A),
    errorContainer = Color(0xFF8C1D18),
    onErrorContainer = Color.White,
    scrim = Color.Black,
)
