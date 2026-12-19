package io.rurihv.manager.ui.screen

import android.content.Intent
import android.net.Uri
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.twotone.Code
import androidx.compose.material.icons.twotone.Info
import androidx.compose.material.icons.twotone.NotificationsNone
import androidx.compose.material.icons.twotone.Palette
import androidx.compose.material.icons.twotone.PowerSettingsNew
import androidx.compose.material.icons.twotone.RestartAlt
import androidx.compose.material.icons.twotone.SaveAlt
import androidx.compose.material.icons.twotone.Security
import androidx.compose.material.icons.twotone.SpaceDashboard
import androidx.compose.material.icons.twotone.Terminal
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.LargeTopAppBar
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.material3.rememberTopAppBarState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.rurihv.manager.R
import io.rurihv.manager.ui.component.rememberConfirmDialog
import io.rurihv.manager.ui.component.settings.SegmentedColumn
import io.rurihv.manager.ui.component.settings.SettingsBaseWidget
import io.rurihv.manager.ui.component.settings.SettingsJumpPageWidget
import io.rurihv.manager.ui.component.settings.SettingsSwitchWidget
import io.rurihv.manager.ui.theme.LocalUiPreferences
import io.rurihv.manager.ui.theme.ScreenEdgePadding
import io.rurihv.manager.ui.viewmodel.OverviewViewModel
import io.rurihv.manager.ui.viewmodel.ScopeViewModel
import io.rurihv.manager.ui.viewmodel.SettingsViewModel
import kotlinx.coroutines.launch
import org.koin.androidx.compose.koinViewModel

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ToolkitScreen(
    bottomPadding: Dp = 0.dp,
    viewModel: SettingsViewModel = koinViewModel(),
    scopeViewModel: ScopeViewModel = koinViewModel(),
    overviewViewModel: OverviewViewModel = koinViewModel(),
) {
    val context = LocalContext.current
    val uiPrefs = LocalUiPreferences.current
    val config by viewModel.config.collectAsStateWithLifecycle()
    val events by viewModel.events.collectAsStateWithLifecycle()
    val coreInfo by overviewViewModel.coreInfo.collectAsStateWithLifecycle()

    val scrollBehavior = TopAppBarDefaults.exitUntilCollapsedScrollBehavior(rememberTopAppBarState())
    val snackbarHostState = remember { SnackbarHostState() }
    val coroutineScope = rememberCoroutineScope()
    val confirmDialog = rememberConfirmDialog()
    var showEventsSheet by remember { mutableStateOf(false) }

    val showToast = { msg: String ->
        coroutineScope.launch {
            snackbarHostState.currentSnackbarData?.dismiss()
            snackbarHostState.showSnackbar(msg)
        }
    }

    if (showEventsSheet) {
        ModalBottomSheet(
            onDismissRequest = { showEventsSheet = false },
            containerColor = MaterialTheme.colorScheme.surfaceBright,
        ) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = ScreenEdgePadding)
                    .padding(bottom = 24.dp),
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        text = stringResource(R.string.settings_events_title),
                        style = MaterialTheme.typography.titleMedium,
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        TextButton(onClick = viewModel::clearRing) {
                            Text(stringResource(R.string.settings_clear_ring))
                        }
                        FilledTonalButton(onClick = viewModel::pollRing) {
                            Text(stringResource(R.string.settings_poll_ring))
                        }
                    }
                }
                Spacer(modifier = Modifier.height(8.dp))
                if (events.isEmpty()) {
                    Text(
                        text = stringResource(R.string.settings_events_empty),
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(vertical = 24.dp),
                    )
                } else {
                    LazyColumn(
                        modifier = Modifier
                            .fillMaxWidth()
                            .heightIn(max = 360.dp),
                        verticalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        items(events.take(32)) { ev ->
                            val aux = ev.auxAscii.ifEmpty { ev.auxHex }.take(28)
                            Text(
                                text = "#${ev.bpId} PC=${ev.pc} EC=0x${ev.esrEc.toString(16)} X0=${ev.x0}" +
                                    if (aux.isNotEmpty()) " [$aux]" else "",
                                style = MaterialTheme.typography.bodySmall,
                                fontFamily = FontFamily.Monospace,
                                color = MaterialTheme.colorScheme.onSurface,
                            )
                        }
                    }
                }
            }
        }
    }

    Scaffold(
        containerColor = MaterialTheme.colorScheme.surfaceContainer,
        contentWindowInsets = WindowInsets.safeDrawing.only(WindowInsetsSides.Horizontal),
        snackbarHost = {
            SnackbarHost(
                hostState = snackbarHostState,
                modifier = Modifier.padding(bottom = bottomPadding),
            )
        },
        topBar = {
            LargeTopAppBar(
                title = { Text(text = stringResource(R.string.nav_settings)) },
                colors = TopAppBarDefaults.largeTopAppBarColors(
                    containerColor = MaterialTheme.colorScheme.surfaceContainer,
                    scrolledContainerColor = MaterialTheme.colorScheme.surfaceContainer,
                ),
                scrollBehavior = scrollBehavior,
            )
        },
    ) { innerPadding ->
        LazyColumn(
            modifier = Modifier
                .fillMaxSize()
                .nestedScroll(scrollBehavior.nestedScrollConnection),
            contentPadding = PaddingValues(
                top = innerPadding.calculateTopPadding() + 4.dp,
                bottom = bottomPadding + 16.dp,
            ),
        ) {
            item(key = "group_config") {
                SegmentedColumn(title = stringResource(R.string.settings_group_config)) {
                    item(key = "autoload") {
                        SettingsSwitchWidget(
                            icon = Icons.TwoTone.RestartAlt,
                            title = stringResource(R.string.settings_autoload_title),
                            description = stringResource(R.string.settings_autoload_desc),
                            checked = config.autoloadOnBoot,
                            onCheckedChange = viewModel::setAutoloadOnBoot,
                        )
                    }
                    item(key = "scope_isolate") {
                        SettingsSwitchWidget(
                            icon = Icons.TwoTone.Security,
                            title = stringResource(R.string.settings_scope_title),
                            description = stringResource(R.string.settings_scope_desc),
                            checked = config.scopeEnforced,
                            onCheckedChange = scopeViewModel::setScopeEnforced,
                        )
                    }
                }
            }

            item(key = "group_appearance") {
                SegmentedColumn(title = stringResource(R.string.settings_group_appearance)) {
                    item(key = "floating_bar") {
                        SettingsSwitchWidget(
                            icon = Icons.TwoTone.SpaceDashboard,
                            title = stringResource(R.string.settings_floating_bar_title),
                            description = stringResource(R.string.settings_floating_bar_desc),
                            checked = uiPrefs.floatingBottomBar,
                            onCheckedChange = uiPrefs::updateFloatingBottomBar,
                        )
                    }
                    item(key = "dynamic_color") {
                        SettingsSwitchWidget(
                            icon = Icons.TwoTone.Palette,
                            title = stringResource(R.string.settings_dynamic_color_title),
                            description = stringResource(R.string.settings_dynamic_color_desc),
                            checked = uiPrefs.dynamicColor,
                            onCheckedChange = uiPrefs::updateDynamicColor,
                        )
                    }
                    item(key = "nav_badge") {
                        SettingsSwitchWidget(
                            icon = Icons.TwoTone.NotificationsNone,
                            title = stringResource(R.string.settings_nav_badge_title),
                            description = stringResource(R.string.settings_nav_badge_desc),
                            checked = uiPrefs.showNavBadges,
                            onCheckedChange = uiPrefs::updateShowNavBadges,
                        )
                    }
                }
            }

            item(key = "group_tools") {
                SegmentedColumn(title = stringResource(R.string.settings_group_tools)) {
                    item(key = "event_sheet") {
                        SettingsJumpPageWidget(
                            icon = Icons.TwoTone.Terminal,
                            title = stringResource(R.string.settings_events_title),
                            description = stringResource(R.string.settings_events_desc, events.size),
                            onClick = {
                                viewModel.pollRing()
                                showEventsSheet = true
                            },
                        )
                    }
                    item(key = "unload_all") {
                        SettingsJumpPageWidget(
                            icon = Icons.TwoTone.PowerSettingsNew,
                            title = stringResource(R.string.settings_unload_all_title),
                            description = stringResource(R.string.settings_unload_all_desc),
                            onClick = {
                                confirmDialog.showConfirm(
                                    title = context.getString(R.string.settings_unload_all_title),
                                    content = context.getString(R.string.settings_unload_all_confirm),
                                    onConfirm = {
                                        viewModel.unloadAllModules()
                                        showToast(context.getString(R.string.settings_unload_all_done))
                                    },
                                )
                            },
                        )
                    }
                    item(key = "export_btf") {
                        SettingsJumpPageWidget(
                            icon = Icons.TwoTone.SaveAlt,
                            title = stringResource(R.string.settings_export_btf_title),
                            description = stringResource(R.string.settings_export_btf_desc),
                            onClick = {
                                viewModel.exportVerifiedBundle { savedPath ->
                                    showToast(context.getString(R.string.settings_export_done, savedPath))
                                }
                            },
                        )
                    }
                }
            }

            item(key = "group_about") {
                val githubUrl = stringResource(R.string.settings_github_url)
                SegmentedColumn(title = stringResource(R.string.settings_group_about)) {
                    item(key = "about_app") {
                        SettingsBaseWidget(
                            icon = Icons.TwoTone.Info,
                            title = stringResource(R.string.app_name),
                            description = stringResource(R.string.settings_about_version, coreInfo.abiVersion),
                        )
                    }
                    item(key = "about_github") {
                        SettingsJumpPageWidget(
                            icon = Icons.TwoTone.Code,
                            title = stringResource(R.string.settings_github_title),
                            description = githubUrl,
                            onClick = {
                                runCatching {
                                    context.startActivity(
                                        Intent(Intent.ACTION_VIEW, Uri.parse(githubUrl)),
                                    )
                                }
                            },
                        )
                    }
                }
            }
        }
    }
}
