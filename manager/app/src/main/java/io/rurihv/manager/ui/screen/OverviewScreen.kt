package io.rurihv.manager.ui.screen

import android.os.Build
import android.system.Os
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.twotone.Android
import androidx.compose.material.icons.twotone.DeveloperBoard
import androidx.compose.material.icons.twotone.Layers
import androidx.compose.material.icons.twotone.Memory
import androidx.compose.material.icons.twotone.Security
import androidx.compose.material.icons.twotone.Smartphone
import androidx.compose.material.icons.twotone.Tag
import androidx.compose.material.icons.twotone.TaskAlt
import androidx.compose.material.icons.twotone.Tune
import androidx.compose.material.icons.twotone.Warning
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.LargeTopAppBar
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.material3.rememberTopAppBarState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.rurihv.manager.R
import io.rurihv.manager.ui.component.LabelText
import io.rurihv.manager.ui.component.settings.SegmentedColumn
import io.rurihv.manager.ui.component.settings.SettingsBaseWidget
import io.rurihv.manager.ui.theme.ScreenEdgePadding
import io.rurihv.manager.ui.viewmodel.OverviewViewModel
import io.rurihv.manager.ui.viewmodel.ScopeViewModel
import kotlinx.coroutines.delay
import org.koin.androidx.compose.koinViewModel
import java.io.File

private fun readSystemProp(key: String, fallback: String = ""): String {
    return runCatching {
        val cls = Class.forName("android.os.SystemProperties")
        val get = cls.getMethod("get", String::class.java, String::class.java)
        (get.invoke(null, key, fallback) as? String)?.ifEmpty { fallback } ?: fallback
    }.getOrDefault(fallback)
}

private fun readSelinuxMode(): Int {
    val selinuxDir = File("/sys/fs/selinux")
    val enforceFile = File(selinuxDir, "enforce")
    if (!selinuxDir.exists() && !enforceFile.exists()) {
        return -1
    }
    return try {
        val raw = enforceFile.readText().trim()
        if (raw == "1") 1 else 0
    } catch (_: SecurityException) {
        1
    } catch (_: java.io.IOException) {
        // /sys/fs/selinux/enforce has 0644 DAC permissions; an open/read denial on an
        // existing selinuxfs mount occurs only when SELinux MAC is actively Enforcing.
        if (selinuxDir.exists()) 1 else -1
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun OverviewScreen(
    bottomPadding: Dp = 0.dp,
    viewModel: OverviewViewModel = koinViewModel(),
    scopeViewModel: ScopeViewModel = koinViewModel(),
) {
    val coreInfo by viewModel.coreInfo.collectAsStateWithLifecycle()
    val installedModules by viewModel.installedModules.collectAsStateWithLifecycle()
    val scopeConfig by scopeViewModel.config.collectAsStateWithLifecycle()

    val scrollBehavior = TopAppBarDefaults.exitUntilCollapsedScrollBehavior(rememberTopAppBarState())

    val deviceModel = remember {
        val brand = Build.MANUFACTURER.replaceFirstChar { it.uppercase() }
        "$brand ${Build.MODEL} (${Build.DEVICE})"
    }
    val kernelRelease = remember {
        runCatching { Os.uname().release }.getOrDefault(System.getProperty("os.version").orEmpty())
    }
    val androidVer = remember {
        "${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})"
    }
    val activeSlot = remember {
        readSystemProp("ro.boot.slot_suffix", "_b")
    }
    val selinuxMode = remember { readSelinuxMode() }

    LaunchedEffect(Unit) {
        while (true) {
            viewModel.refresh()
            delay(3000L)
        }
    }

    Scaffold(
        containerColor = MaterialTheme.colorScheme.surfaceContainer,
        contentWindowInsets = WindowInsets.safeDrawing.only(WindowInsetsSides.Horizontal),
        topBar = {
            LargeTopAppBar(
                title = { Text(text = stringResource(R.string.app_name)) },
                colors = TopAppBarDefaults.largeTopAppBarColors(
                    containerColor = MaterialTheme.colorScheme.surfaceContainer,
                    scrolledContainerColor = MaterialTheme.colorScheme.surfaceContainer,
                ),
                scrollBehavior = scrollBehavior,
            )
        },
    ) { innerPadding ->
        Column(
            modifier = Modifier
                .fillMaxSize()
                .nestedScroll(scrollBehavior.nestedScrollConnection)
                .verticalScroll(rememberScrollState())
                .padding(innerPadding)
                .padding(horizontal = ScreenEdgePadding),
        ) {
            Spacer(modifier = Modifier.height(4.dp))

            if (coreInfo.safeMode) {
                SettingsBaseWidget(
                    icon = Icons.TwoTone.Warning,
                    iconSize = 18.dp,
                    isError = true,
                    containerColor = MaterialTheme.colorScheme.errorContainer,
                    title = stringResource(R.string.home_safemode_title),
                    description = stringResource(
                        R.string.home_safemode_desc,
                        coreInfo.bootStrikes,
                    ),
                    onClick = viewModel::clearSafeMode,
                )
                Spacer(modifier = Modifier.height(10.dp))
            }

            // Hero StatusCard (BakaSU style)
            if (coreInfo.hardwareBacked) {
                SettingsBaseWidget(
                    icon = Icons.TwoTone.TaskAlt,
                    iconSize = 18.dp,
                    title = stringResource(R.string.home_working),
                    description = stringResource(
                        R.string.home_short_info,
                        scopeConfig.authorizedUids.size,
                        installedModules.size,
                    ),
                    containerColor = MaterialTheme.colorScheme.primaryContainer,
                    foreContent = {
                        Spacer(modifier = Modifier.width(8.dp))
                        LabelText(
                            label = "Built-in",
                            containerColor = MaterialTheme.colorScheme.primary,
                        )
                        Spacer(modifier = Modifier.width(6.dp))
                        LabelText(
                            label = "EL2",
                            containerColor = MaterialTheme.colorScheme.primary,
                        )
                    },
                    onClick = viewModel::refresh,
                )
            } else {
                SettingsBaseWidget(
                    icon = Icons.TwoTone.Warning,
                    iconSize = 18.dp,
                    isError = true,
                    containerColor = MaterialTheme.colorScheme.errorContainer,
                    title = stringResource(R.string.home_inactive),
                    description = stringResource(R.string.home_inactive_desc),
                    onClick = viewModel::refresh,
                )
            }

            Spacer(modifier = Modifier.height(10.dp))

            SegmentedColumn(
                title = stringResource(R.string.home_version_info),
                modifier = Modifier.fillMaxWidth(),
                contentPadding = PaddingValues(vertical = 4.dp),
            ) {
                item(key = "ver_device") {
                    SettingsBaseWidget(
                        icon = Icons.TwoTone.Smartphone,
                        title = stringResource(R.string.home_device_model),
                        description = deviceModel,
                    )
                }
                item(key = "ver_kernel") {
                    SettingsBaseWidget(
                        icon = Icons.TwoTone.DeveloperBoard,
                        title = stringResource(R.string.home_kernel),
                        description = kernelRelease,
                    )
                }
                item(key = "ver_android") {
                    SettingsBaseWidget(
                        icon = Icons.TwoTone.Android,
                        title = stringResource(R.string.home_android_version),
                        description = androidVer,
                    )
                }
                item(key = "ver_manager") {
                    SettingsBaseWidget(
                        icon = Icons.TwoTone.Tag,
                        title = stringResource(R.string.home_manager_version),
                        description = "1.0.0 (ABI v${coreInfo.abiVersion})",
                    )
                }
            }

            SegmentedColumn(
                title = stringResource(R.string.home_status_info),
                modifier = Modifier.fillMaxWidth(),
                contentPadding = PaddingValues(vertical = 4.dp),
            ) {
                item(key = "st_selinux") {
                    val selinuxText = when (selinuxMode) {
                        1 -> stringResource(R.string.selinux_enforcing)
                        0 -> stringResource(R.string.selinux_permissive)
                        else -> stringResource(R.string.selinux_unknown)
                    }
                    SettingsBaseWidget(
                        icon = Icons.TwoTone.Security,
                        title = stringResource(R.string.home_selinux_status),
                        description = selinuxText,
                    )
                }
                item(key = "st_slot") {
                    SettingsBaseWidget(
                        icon = Icons.TwoTone.Memory,
                        title = stringResource(R.string.home_active_slot),
                        description = activeSlot,
                    )
                }
                item(key = "st_s2pool") {
                    SettingsBaseWidget(
                        icon = Icons.TwoTone.Layers,
                        title = stringResource(R.string.home_s2_pool),
                        description = stringResource(
                            R.string.home_s2_pool_val,
                            coreInfo.s2PoolUsed,
                            coreInfo.s2PoolTotal,
                        ),
                    )
                }
                item(key = "st_boot_guard") {
                    val guardText = if (coreInfo.safeMode) {
                        stringResource(R.string.home_boot_guard_safe, coreInfo.bootStrikes)
                    } else {
                        stringResource(
                            R.string.home_boot_guard_ok,
                            coreInfo.earlyAutoloaded,
                            coreInfo.bootStrikes,
                        )
                    }
                    SettingsBaseWidget(
                        icon = if (coreInfo.safeMode) Icons.TwoTone.Warning else Icons.TwoTone.TaskAlt,
                        title = stringResource(R.string.home_boot_guard_title),
                        description = guardText,
                        onClick = if (coreInfo.safeMode) viewModel::clearSafeMode else null,
                    )
                }
                item(key = "st_watch") {
                    val watchText = if (coreInfo.watchActive) {
                        stringResource(R.string.home_watch_active, coreInfo.watchPgdPa)
                    } else {
                        stringResource(R.string.home_watch_idle)
                    }
                    SettingsBaseWidget(
                        icon = Icons.TwoTone.Tune,
                        title = stringResource(R.string.home_watch_status),
                        description = watchText,
                    )
                }
            }

            Spacer(modifier = Modifier.height(bottomPadding + 16.dp))
        }
    }
}
