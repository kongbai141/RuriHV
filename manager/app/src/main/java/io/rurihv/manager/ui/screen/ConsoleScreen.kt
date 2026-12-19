package io.rurihv.manager.ui.screen

import android.content.Intent
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.twotone.Wysiwyg
import androidx.compose.material.icons.twotone.Add
import androidx.compose.material.icons.twotone.Check
import androidx.compose.material.icons.twotone.Close
import androidx.compose.material.icons.twotone.Delete
import androidx.compose.material.icons.twotone.Extension
import androidx.compose.material.icons.twotone.MoreVert
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FloatingActionButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LargeTopAppBar
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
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
import androidx.compose.ui.draw.clip
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.rurihv.manager.R
import io.rurihv.manager.domain.model.El2InsmodResult
import io.rurihv.manager.domain.model.InstalledRuriModule
import io.rurihv.manager.ui.component.CompactSearchBar
import io.rurihv.manager.ui.component.LabelText
import io.rurihv.manager.ui.component.rememberConfirmDialog
import io.rurihv.manager.ui.component.rememberCustomDialog
import io.rurihv.manager.ui.theme.ScreenEdgePadding
import io.rurihv.manager.ui.viewmodel.ModulesViewModel
import io.rurihv.manager.ui.webui.ModuleWebUiActivity
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.koin.androidx.compose.koinViewModel

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ConsoleScreen(
    bottomPadding: Dp = 0.dp,
    viewModel: ModulesViewModel = koinViewModel(),
) {
    val context = LocalContext.current
    val modules by viewModel.modules.collectAsStateWithLifecycle()
    val scrollBehavior = TopAppBarDefaults.exitUntilCollapsedScrollBehavior(rememberTopAppBarState())
    val snackbarHostState = remember { SnackbarHostState() }
    val coroutineScope = rememberCoroutineScope()
    val confirmDialog = rememberConfirmDialog()

    var searchQuery by rememberSaveable { mutableStateOf("") }
    var pathInput by rememberSaveable { mutableStateOf("/sdcard/Download/hello-el2.zip") }
    var showMenu by remember { mutableStateOf(false) }
    var isRefreshing by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        viewModel.refresh()
    }

    val filteredModules = remember(modules, searchQuery) {
        val q = searchQuery.trim().lowercase()
        if (q.isEmpty()) {
            modules
        } else {
            modules.filter { m ->
                m.name.lowercase().contains(q) ||
                    m.id.lowercase().contains(q) ||
                    m.description.lowercase().contains(q)
            }
        }
    }

    val showToast = { msg: String ->
        coroutineScope.launch {
            snackbarHostState.currentSnackbarData?.dismiss()
            snackbarHostState.showSnackbar(msg)
        }
    }

    val handleInstallOutcome = { displayName: String, outcome: Result<El2InsmodResult> ->
        outcome.fold(
            onSuccess = { res ->
                if (res.ok) {
                    showToast(context.getString(R.string.modules_installed_toast, displayName, res.modId))
                } else {
                    showToast(context.getString(R.string.modules_failed_toast, res.error.ifEmpty { "rc=${res.rc}" }))
                }
            },
            onFailure = { err ->
                showToast(context.getString(R.string.modules_failed_toast, err.message ?: "invalid archive"))
            },
        )
    }

    val pkgPickerLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocument(),
    ) { uri ->
        if (uri != null) {
            var displayName = uri.lastPathSegment ?: "module.zip"
            runCatching {
                context.contentResolver.query(uri, null, null, null, null)?.use { cursor ->
                    val idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                    if (idx >= 0 && cursor.moveToFirst()) {
                        displayName = cursor.getString(idx) ?: displayName
                    }
                }
            }
            val bytes = runCatching {
                context.contentResolver.openInputStream(uri)?.use { it.readBytes() }
            }.getOrNull()
            if (bytes != null && bytes.isNotEmpty()) {
                viewModel.installFromBytes(displayName, bytes) { out ->
                    handleInstallOutcome(displayName, out)
                }
            } else {
                showToast(context.getString(R.string.modules_failed_toast, "unable to read file"))
            }
        }
    }

    val pathDialog = rememberCustomDialog { dismiss ->
        AlertDialog(
            onDismissRequest = dismiss,
            containerColor = MaterialTheme.colorScheme.surfaceBright,
            title = { Text(text = stringResource(R.string.modules_path_dialog_title)) },
            text = {
                OutlinedTextField(
                    value = pathInput,
                    onValueChange = { pathInput = it },
                    modifier = Modifier.fillMaxWidth(),
                    singleLine = true,
                    label = { Text(text = stringResource(R.string.modules_path_label)) },
                )
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        val name = pathInput.substringAfterLast('/')
                        viewModel.installFromPath(pathInput) { out ->
                            handleInstallOutcome(name, out)
                        }
                        dismiss()
                    },
                ) {
                    Text(text = stringResource(R.string.dialog_ok))
                }
            },
            dismissButton = {
                TextButton(onClick = dismiss) {
                    Text(text = stringResource(R.string.dialog_cancel))
                }
            },
        )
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
        floatingActionButton = {
            FloatingActionButton(
                modifier = Modifier.padding(bottom = bottomPadding + 4.dp),
                containerColor = MaterialTheme.colorScheme.primary,
                contentColor = MaterialTheme.colorScheme.onPrimary,
                onClick = { pkgPickerLauncher.launch(arrayOf("*/*")) },
            ) {
                Icon(
                    imageVector = Icons.TwoTone.Add,
                    contentDescription = null,
                )
            }
        },
        topBar = {
            Column {
                LargeTopAppBar(
                    title = { Text(text = stringResource(R.string.nav_modules)) },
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
                                    text = { Text(stringResource(R.string.modules_menu_install_path)) },
                                    onClick = {
                                        showMenu = false
                                        pathDialog.show()
                                    },
                                )
                                DropdownMenuItem(
                                    text = { Text(stringResource(R.string.modules_menu_reseed)) },
                                    onClick = {
                                        showMenu = false
                                        viewModel.reseedBuiltins()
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
                    placeholder = stringResource(R.string.modules_search_placeholder),
                )
            }
        },
    ) { innerPadding ->
        PullToRefreshBox(
            isRefreshing = isRefreshing,
            onRefresh = {
                coroutineScope.launch {
                    isRefreshing = true
                    viewModel.refresh()
                    delay(350L)
                    isRefreshing = false
                }
            },
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding),
        ) {
            if (filteredModules.isEmpty()) {
                Box(
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(bottom = bottomPadding),
                    contentAlignment = Alignment.Center,
                ) {
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        Icon(
                            imageVector = Icons.TwoTone.Extension,
                            contentDescription = null,
                            tint = MaterialTheme.colorScheme.primary,
                            modifier = Modifier
                                .size(88.dp)
                                .padding(bottom = 14.dp),
                        )
                        Text(
                            text = if (searchQuery.isNotEmpty()) {
                                stringResource(R.string.modules_search_empty)
                            } else {
                                stringResource(R.string.modules_empty)
                            },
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
                    contentPadding = PaddingValues(
                        start = ScreenEdgePadding,
                        end = ScreenEdgePadding,
                        top = 6.dp,
                        bottom = bottomPadding + 88.dp,
                    ),
                    verticalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    items(
                        items = filteredModules,
                        key = { mod -> "mod_${mod.id}" },
                    ) { mod ->
                        val openWebUi = {
                            val intent = Intent(context, ModuleWebUiActivity::class.java).apply {
                                putExtra(ModuleWebUiActivity.EXTRA_MODULE_ID, mod.id)
                                putExtra(ModuleWebUiActivity.EXTRA_MODULE_TITLE, mod.name)
                            }
                            context.startActivity(intent)
                        }
                        BakaModuleCard(
                            mod = mod,
                            onToggleEnabled = { enabled ->
                                viewModel.setEnabled(mod.id, enabled) { res ->
                                    if (enabled && !res.ok) {
                                        showToast(
                                            context.getString(
                                                R.string.modules_failed_toast,
                                                res.error.ifEmpty { "rc=${res.rc}" },
                                            ),
                                        )
                                    }
                                }
                            },
                            onOpenWebUi = openWebUi,
                            onUninstall = {
                                confirmDialog.showConfirm(
                                    title = context.getString(R.string.modules_uninstall_title),
                                    content = context.getString(R.string.modules_uninstall_confirm, mod.name),
                                    onConfirm = {
                                        viewModel.uninstall(mod.id)
                                        showToast(context.getString(R.string.modules_uninstalled_toast, mod.name))
                                    },
                                )
                            },
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun BakaModuleCard(
    mod: InstalledRuriModule,
    onToggleEnabled: (Boolean) -> Unit,
    onOpenWebUi: () -> Unit,
    onUninstall: () -> Unit,
) {
    val live = mod.liveEl2
    val isLive = live != null
    val verLabel = stringResource(R.string.modules_version)
    val authorLabel = stringResource(R.string.modules_author)

    Surface(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(16.dp))
            .then(
                if (isLive && mod.hasWebUi) {
                    Modifier.clickable(onClick = onOpenWebUi)
                } else {
                    Modifier
                },
            ),
        shape = RoundedCornerShape(16.dp),
        color = MaterialTheme.colorScheme.surfaceBright,
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 16.dp)
                .padding(top = 14.dp, bottom = 6.dp),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Column(modifier = Modifier.weight(1f).padding(end = 12.dp)) {
                    Text(
                        text = mod.name,
                        style = MaterialTheme.typography.titleMedium.copy(
                            fontWeight = FontWeight.SemiBold,
                        ),
                        color = MaterialTheme.colorScheme.onSurface,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Text(
                        text = "$verLabel: ${mod.version}",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    Text(
                        text = "$authorLabel: ${mod.author}",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }

                Switch(
                    checked = isLive,
                    onCheckedChange = onToggleEnabled,
                    thumbContent = {
                        if (isLive) {
                            Icon(
                                imageVector = Icons.TwoTone.Check,
                                contentDescription = null,
                                tint = MaterialTheme.colorScheme.primary,
                                modifier = Modifier.size(SwitchDefaults.IconSize),
                            )
                        } else {
                            Icon(
                                imageVector = Icons.TwoTone.Close,
                                contentDescription = null,
                                tint = MaterialTheme.colorScheme.surfaceBright,
                                modifier = Modifier.size(SwitchDefaults.IconSize),
                            )
                        }
                    },
                )
            }

            if (mod.description.isNotEmpty()) {
                Spacer(modifier = Modifier.height(10.dp))
                Text(
                    text = mod.description,
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 3,
                    overflow = TextOverflow.Ellipsis,
                )
            }

            Spacer(modifier = Modifier.height(12.dp))
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier.fillMaxWidth(),
            ) {
                LabelText(
                    label = mod.id,
                    containerColor = MaterialTheme.colorScheme.primary,
                )
                if (live != null) {
                    LabelText(
                        label = "EL2 #${live.modId}",
                        containerColor = MaterialTheme.colorScheme.tertiary,
                    )
                    LabelText(
                        label = "${live.nrPages * 4} KB",
                        containerColor = MaterialTheme.colorScheme.secondaryContainer,
                    )
                }
            }

            Spacer(modifier = Modifier.height(14.dp))
            HorizontalDivider(
                thickness = Dp.Hairline,
                color = MaterialTheme.colorScheme.outlineVariant.copy(alpha = 0.55f),
            )

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                if (mod.hasWebUi) {
                    val btnColors = ButtonDefaults.filledTonalButtonColors()
                    Surface(
                        modifier = Modifier
                            .padding(vertical = 5.dp)
                            .defaultMinSize(minWidth = 52.dp, minHeight = 32.dp)
                            .clip(ButtonDefaults.filledTonalShape)
                            .then(
                                if (isLive) Modifier.clickable(onClick = onOpenWebUi) else Modifier,
                            ),
                        shape = ButtonDefaults.filledTonalShape,
                        color = if (isLive) btnColors.containerColor else btnColors.disabledContainerColor,
                        contentColor = if (isLive) btnColors.contentColor else btnColors.disabledContentColor,
                    ) {
                        Box(contentAlignment = Alignment.Center) {
                            Icon(
                                imageVector = Icons.AutoMirrored.TwoTone.Wysiwyg,
                                contentDescription = null,
                                modifier = Modifier.size(18.dp),
                            )
                        }
                    }
                }

                Spacer(modifier = Modifier.weight(1f))

                val delColors = ButtonDefaults.filledTonalButtonColors()
                Surface(
                    modifier = Modifier
                        .padding(vertical = 5.dp)
                        .defaultMinSize(minWidth = 52.dp, minHeight = 32.dp)
                        .clip(ButtonDefaults.filledTonalShape)
                        .clickable(onClick = onUninstall),
                    shape = ButtonDefaults.filledTonalShape,
                    color = delColors.containerColor,
                    contentColor = delColors.contentColor,
                ) {
                    Box(contentAlignment = Alignment.Center) {
                        Icon(
                            imageVector = Icons.TwoTone.Delete,
                            contentDescription = null,
                            modifier = Modifier.size(18.dp),
                        )
                    }
                }
            }
        }
    }
}
