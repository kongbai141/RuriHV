package io.rurihv.manager.ui.screen

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.twotone.AdminPanelSettings
import androidx.compose.material.icons.twotone.Extension
import androidx.compose.material.icons.twotone.Home
import androidx.compose.material.icons.twotone.Settings
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.rurihv.manager.R
import io.rurihv.manager.ui.component.HorizontalPagerWithInteraction
import io.rurihv.manager.ui.component.NavTabSpec
import io.rurihv.manager.ui.component.RuriHVBottomBar
import io.rurihv.manager.ui.theme.LocalUiPreferences
import io.rurihv.manager.ui.viewmodel.OverviewViewModel
import io.rurihv.manager.ui.viewmodel.ScopeViewModel
import kotlinx.coroutines.launch
import org.koin.androidx.compose.koinViewModel

@Composable
fun MainScreen(
    overviewViewModel: OverviewViewModel = koinViewModel(),
    scopeViewModel: ScopeViewModel = koinViewModel(),
) {
    val uiPrefs = LocalUiPreferences.current
    val installedModules by overviewViewModel.installedModules.collectAsStateWithLifecycle()
    val scopeConfig by scopeViewModel.config.collectAsStateWithLifecycle()

    val tabs = remember(scopeConfig.authorizedUids.size, installedModules.size) {
        listOf(
            NavTabSpec(R.string.nav_home, Icons.TwoTone.Home, 0),
            NavTabSpec(R.string.nav_scope, Icons.TwoTone.AdminPanelSettings, scopeConfig.authorizedUids.size),
            NavTabSpec(R.string.nav_modules, Icons.TwoTone.Extension, installedModules.size),
            NavTabSpec(R.string.nav_settings, Icons.TwoTone.Settings, 0),
        )
    }

    val pagerState = rememberPagerState(pageCount = { tabs.size })
    val coroutineScope = rememberCoroutineScope()
    val onSelectTab: (Int) -> Unit = { index ->
        coroutineScope.launch {
            pagerState.animateScrollToPage(index)
        }
    }

    BackHandler(enabled = pagerState.currentPage != 0) {
        onSelectTab(0)
    }

    if (uiPrefs.floatingBottomBar) {
        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(MaterialTheme.colorScheme.surfaceContainer),
        ) {
            HorizontalPagerWithInteraction(
                state = pagerState,
                modifier = Modifier.fillMaxSize(),
            ) { page ->
                when (page) {
                    0 -> OverviewScreen(bottomPadding = 96.dp)
                    1 -> TargetsScreen(bottomPadding = 96.dp)
                    2 -> ConsoleScreen(bottomPadding = 96.dp)
                    else -> ToolkitScreen(bottomPadding = 96.dp)
                }
            }

            RuriHVBottomBar(
                tabs = tabs,
                selectedIndex = pagerState.currentPage,
                floatingStyle = true,
                showBadges = uiPrefs.showNavBadges,
                onSelect = onSelectTab,
                modifier = Modifier.align(Alignment.BottomCenter),
            )
        }
    } else {
        Scaffold(
            contentWindowInsets = WindowInsets(0, 0, 0, 0),
            containerColor = MaterialTheme.colorScheme.surfaceContainer,
            bottomBar = {
                RuriHVBottomBar(
                    tabs = tabs,
                    selectedIndex = pagerState.currentPage,
                    floatingStyle = false,
                    showBadges = uiPrefs.showNavBadges,
                    onSelect = onSelectTab,
                )
            },
        ) { innerPadding ->
            val bottomPad = innerPadding.calculateBottomPadding()
            HorizontalPagerWithInteraction(
                state = pagerState,
                modifier = Modifier.fillMaxSize(),
            ) { page ->
                when (page) {
                    0 -> OverviewScreen(bottomPadding = bottomPad)
                    1 -> TargetsScreen(bottomPadding = bottomPad)
                    2 -> ConsoleScreen(bottomPadding = bottomPad)
                    else -> ToolkitScreen(bottomPadding = bottomPad)
                }
            }
        }
    }
}
