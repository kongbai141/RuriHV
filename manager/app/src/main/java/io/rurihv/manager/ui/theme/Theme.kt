package io.rurihv.manager.ui.theme

import android.app.Activity
import android.content.Context
import android.os.Build
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.unit.dp

val ScreenEdgePadding = 16.dp

@Stable
class UiPreferencesState(context: Context) {
    private val prefs = context.getSharedPreferences("rurihv_ui_prefs", Context.MODE_PRIVATE)

    var floatingBottomBar by mutableStateOf(prefs.getBoolean("floating_bottom_bar", false))
        private set

    var dynamicColor by mutableStateOf(prefs.getBoolean("dynamic_color", false))
        private set

    var showNavBadges by mutableStateOf(prefs.getBoolean("show_nav_badges", true))
        private set

    fun updateFloatingBottomBar(enabled: Boolean) {
        floatingBottomBar = enabled
        prefs.edit().putBoolean("floating_bottom_bar", enabled).apply()
    }

    fun updateDynamicColor(enabled: Boolean) {
        dynamicColor = enabled
        prefs.edit().putBoolean("dynamic_color", enabled).apply()
    }

    fun updateShowNavBadges(enabled: Boolean) {
        showNavBadges = enabled
        prefs.edit().putBoolean("show_nav_badges", enabled).apply()
    }
}

val LocalUiPreferences = compositionLocalOf<UiPreferencesState> {
    error("LocalUiPreferences not provided")
}

private val RuriHvDarkColors = darkColorScheme(
    primary = Color(0xFFFFB0CF),
    onPrimary = Color(0xFF5D0F38),
    primaryContainer = Color(0xFF7B2750),
    onPrimaryContainer = Color(0xFFFFD8E6),
    secondary = Color(0xFFE4BDCB),
    onSecondary = Color(0xFF432934),
    secondaryContainer = Color(0xFF5C3F4B),
    onSecondaryContainer = Color(0xFFFFD8E6),
    tertiary = Color(0xFFF0BC95),
    onTertiary = Color(0xFF48290C),
    tertiaryContainer = Color(0xFF623F20),
    onTertiaryContainer = Color(0xFFFFDCC4),
    background = Color(0xFF191114),
    surface = Color(0xFF191114),
    surfaceContainerLowest = Color(0xFF130C0F),
    surfaceContainerLow = Color(0xFF21191C),
    surfaceContainer = Color(0xFF261D20),
    surfaceContainerHigh = Color(0xFF31272B),
    surfaceContainerHighest = Color(0xFF3C3135),
    surfaceBright = Color(0xFF2E2327),
    onSurface = Color(0xFFEFDFE3),
    onSurfaceVariant = Color(0xFFD6C1C8),
    outline = Color(0xFF9E8C92),
    outlineVariant = Color(0xFF514348),
)

private val RuriHvLightColors = lightColorScheme(
    primary = Color(0xFFB83273),
    onPrimary = Color(0xFFFFFFFF),
    primaryContainer = Color(0xFFFFD8E6),
    onPrimaryContainer = Color(0xFF3D0020),
    secondary = Color(0xFF755662),
    onSecondary = Color(0xFFFFFFFF),
    secondaryContainer = Color(0xFFFFD8E6),
    onSecondaryContainer = Color(0xFF2B151F),
    tertiary = Color(0xFF7D5636),
    onTertiary = Color(0xFFFFFFFF),
    tertiaryContainer = Color(0xFFFFDCC4),
    onTertiaryContainer = Color(0xFF2F1500),
    background = Color(0xFFFCF4F7),
    surface = Color(0xFFFCF4F7),
    surfaceContainerLowest = Color(0xFFFFFFFF),
    surfaceContainerLow = Color(0xFFFFF0F5),
    surfaceContainer = Color(0xFFF7EBEF),
    surfaceContainerHigh = Color(0xFFF1E5E9),
    surfaceContainerHighest = Color(0xFFEBDFE4),
    surfaceBright = Color(0xFFFFFFFF),
    onSurface = Color(0xFF22191C),
    onSurfaceVariant = Color(0xFF514348),
    outline = Color(0xFF847379),
    outlineVariant = Color(0xFFD6C1C8),
)

@Composable
fun RuriHvTheme(
    darkTheme: Boolean = isSystemInDarkTheme(),
    content: @Composable () -> Unit,
) {
    val context = LocalContext.current
    val uiPrefs = remember(context) { UiPreferencesState(context.applicationContext) }
    val useDynamic = uiPrefs.dynamicColor

    val baseScheme = when {
        useDynamic && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S -> {
            if (darkTheme) dynamicDarkColorScheme(context) else dynamicLightColorScheme(context)
        }
        darkTheme -> RuriHvDarkColors
        else -> RuriHvLightColors
    }

    val colorScheme = if (!darkTheme) {
        baseScheme.copy(
            surfaceBright = Color.White,
        )
    } else {
        baseScheme
    }

    val view = LocalView.current
    if (!view.isInEditMode) {
        SideEffect {
            val activity = context as? ComponentActivity
            if (activity != null) {
                val transparent = android.graphics.Color.TRANSPARENT
                val barStyle = if (darkTheme) {
                    SystemBarStyle.dark(transparent)
                } else {
                    SystemBarStyle.light(transparent, transparent)
                }
                activity.enableEdgeToEdge(
                    statusBarStyle = barStyle,
                    navigationBarStyle = barStyle,
                )
            } else {
                (context as? Activity)?.window?.statusBarColor = Color.Transparent.toArgb()
            }
        }
    }

    CompositionLocalProvider(LocalUiPreferences provides uiPrefs) {
        MaterialTheme(
            colorScheme = colorScheme,
            content = content,
        )
    }
}
