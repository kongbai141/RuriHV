package io.rurihv.manager.ui.screen

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.twotone.Check
import androidx.compose.material.icons.twotone.MoreVert
import androidx.compose.material.icons.twotone.SearchOff
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LargeTopAppBar
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.material3.rememberTopAppBarState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.rurihv.manager.R
import io.rurihv.manager.domain.model.TargetAppInfo
import io.rurihv.manager.ui.component.CompactSearchBar
import io.rurihv.manager.ui.component.LabelText
import io.rurihv.manager.ui.component.PackageIcon
import io.rurihv.manager.ui.component.settings.SettingsSwitchWidget
import io.rurihv.manager.ui.component.settings.lazySegmentedColumn
import io.rurihv.manager.ui.viewmodel.ScopeViewModel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.koin.androidx.compose.koinViewModel

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun TargetsScreen(
    bottomPadding: Dp = 0.dp,
    viewModel: ScopeViewModel = koinViewModel(),
) {
    val config by viewModel.config.collectAsStateWithLifecycle()
    val apps by viewModel.installedApps.collectAsStateWithLifecycle()
    val scrollBehavior = TopAppBarDefaults.exitUntilCollapsedScrollBehavior(rememberTopAppBarState())
    val coroutineScope = rememberCoroutineScope()

    var searchQuery by rememberSaveable { mutableStateOf("") }
    var showSystemApps by rememberSaveable { mutableStateOf(false) }
    var onlyAllowed by rememberSaveable { mutableStateOf(false) }
    var showMenu by remember { mutableStateOf(false) }
    var isRefreshing by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        if (apps.isEmpty()) {
            viewModel.refreshApps()
        }
    }

    val filteredApps = remember(apps, searchQuery, showSystemApps, onlyAllowed, config.authorizedUids) {
        val q = searchQuery.trim().lowercase()
        apps.asSequence()
            .filter { app ->
                val allowSys = showSystemApps || !app.isSystem || config.authorizedUids.contains(app.uid)
                val allowFilter = !onlyAllowed || config.authorizedUids.contains(app.uid)
                val queryMatch = q.isEmpty() ||
                    app.label.lowercase().contains(q) ||
                    app.packageName.lowercase().contains(q) ||
                    app.uid.toString().contains(q)
                allowSys && allowFilter && queryMatch
            }
            .sortedWith(
                compareByDescending<TargetAppInfo> { config.authorizedUids.contains(it.uid) }
                    .thenBy { it.label.lowercase() },
            )
            .toList()
    }

    Scaffold(
        containerColor = MaterialTheme.colorScheme.surfaceContainer,
        contentWindowInsets = WindowInsets.safeDrawing.only(WindowInsetsSides.Horizontal),
        topBar = {
            Column {
                LargeTopAppBar(
                    title = { Text(text = stringResource(R.string.nav_scope)) },
                    colors = TopAppBarDefaults.largeTopAppBarColors(
                        containerColor = MaterialTheme.colorScheme.surfaceContainer,
                        scrolledContainerColor = MaterialTheme.colorScheme.surfaceContainer,
                    ),
                    actions = {
                        Box {
                            IconButton(onClick = { showMenu = true }) {
                                Icon(
                                    imageVector = Icons.TwoTone.MoreVert,
                                    contentDescription = null,
                                )
                            }
                            DropdownMenu(
                                expanded = showMenu,
                                onDismissRequest = { showMenu = false },
                                shape = RoundedCornerShape(16.dp),
                                containerColor = MaterialTheme.colorScheme.surfaceBright,
                            ) {
                                DropdownMenuItem(
                                    text = { Text(stringResource(R.string.scope_menu_enforce)) },
                                    trailingIcon = if (config.scopeEnforced) {
                                        { Icon(Icons.TwoTone.Check, contentDescription = null) }
                                    } else {
                                        null
                                    },
                                    onClick = {
                                        viewModel.setScopeEnforced(!config.scopeEnforced)
                                    },
                                )
                                DropdownMenuItem(
                                    text = { Text(stringResource(R.string.scope_menu_show_system)) },
                                    trailingIcon = if (showSystemApps) {
                                        { Icon(Icons.TwoTone.Check, contentDescription = null) }
                                    } else {
                                        null
                                    },
                                    onClick = {
                                        showSystemApps = !showSystemApps
                                    },
                                )
                                DropdownMenuItem(
                                    text = { Text(stringResource(R.string.scope_menu_only_allowed)) },
                                    trailingIcon = if (onlyAllowed) {
                                        { Icon(Icons.TwoTone.Check, contentDescription = null) }
                                    } else {
                                        null
                                    },
                                    onClick = {
                                        onlyAllowed = !onlyAllowed
                                    },
                                )
                            }
                        }
                    },
                    scrollBehavior = scrollBehavior,
                )
                CompactSearchBar(
                    query = searchQuery,
                    onQueryChange = { searchQuery = it },
                    placeholder = stringResource(R.string.scope_search_placeholder),
                )
            }
        },
    ) { innerPadding ->
        PullToRefreshBox(
            isRefreshing = isRefreshing,
            onRefresh = {
                coroutineScope.launch {
                    isRefreshing = true
                    viewModel.refreshApps()
                    delay(350L)
                    isRefreshing = false
                }
            },
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding),
        ) {
            if (filteredApps.isEmpty()) {
                Box(
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(bottom = bottomPadding),
                    contentAlignment = Alignment.Center,
                ) {
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        Icon(
                            imageVector = Icons.TwoTone.SearchOff,
                            contentDescription = null,
                            tint = MaterialTheme.colorScheme.primary,
                            modifier = Modifier
                                .size(80.dp)
                                .padding(bottom = 12.dp),
                        )
                        Text(
                            text = stringResource(R.string.scope_empty),
                            style = MaterialTheme.typography.bodyLarge,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            textAlign = TextAlign.Center,
                        )
                    }
                }
            } else {
                LazyColumn(
                    modifier = Modifier
                        .fillMaxSize()
                        .nestedScroll(scrollBehavior.nestedScrollConnection),
                    contentPadding = PaddingValues(top = 6.dp, bottom = bottomPadding + 16.dp),
                ) {
                    lazySegmentedColumn(
                        items = filteredApps,
                        key = { _, app -> "scope_app_${app.packageName}" },
                    ) { _, app ->
                        val authorized = config.authorizedUids.contains(app.uid)
                        SettingsSwitchWidget(
                            leadingContent = {
                                PackageIcon(
                                    packageName = app.packageName,
                                    contentDescription = app.label,
                                    modifier = Modifier
                                        .padding(2.dp)
                                        .size(44.dp),
                                )
                            },
                            title = app.label,
                            description = app.packageName,
                            descriptionColumnContent = {
                                Spacer(modifier = Modifier.height(5.dp))
                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                                    modifier = Modifier.fillMaxWidth(),
                                ) {
                                    if (authorized) {
                                        LabelText(
                                            label = "ALLOW",
                                            containerColor = MaterialTheme.colorScheme.primary,
                                        )
                                    } else {
                                        LabelText(
                                            label = "DEFAULT",
                                            containerColor = MaterialTheme.colorScheme.primaryContainer,
                                        )
                                    }
                                    LabelText(
                                        label = "UID ${app.uid}",
                                        containerColor = MaterialTheme.colorScheme.secondaryContainer,
                                    )
                                    if (app.isSystem) {
                                        LabelText(
                                            label = "SYSTEM",
                                            containerColor = MaterialTheme.colorScheme.tertiaryContainer,
                                        )
                                    }
                                }
                            },
                            checked = authorized,
                            onCheckedChange = { checked ->
                                viewModel.toggleUidAuthorized(app.uid, checked)
                            },
                        )
                    }
                }
            }
        }
    }
}
