package io.rurihv.manager.data

import android.content.Context
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.os.Build
import io.rurihv.manager.domain.model.TargetAppInfo
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

class InstalledAppRepository(
    private val context: Context,
    private val applicationScope: CoroutineScope,
) {
    private val _apps = MutableStateFlow<List<TargetAppInfo>>(emptyList())
    val apps: StateFlow<List<TargetAppInfo>> = _apps.asStateFlow()

    init {
        applicationScope.launch {
            refresh()
        }
    }

    private fun queryAppsSync(): List<TargetAppInfo> {
        val pm = context.packageManager
        val packages = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            pm.getInstalledApplications(PackageManager.ApplicationInfoFlags.of(0L))
        } else {
            @Suppress("DEPRECATION")
            pm.getInstalledApplications(0)
        }
        return packages
            .asSequence()
            .filter { info ->
                info.packageName != context.packageName
            }
            .map { info ->
                val isSystem = (info.flags and ApplicationInfo.FLAG_SYSTEM) != 0 &&
                    (info.flags and ApplicationInfo.FLAG_UPDATED_SYSTEM_APP) == 0
                TargetAppInfo(
                    label = pm.getApplicationLabel(info).toString(),
                    packageName = info.packageName,
                    uid = info.uid,
                    isSystem = isSystem,
                )
            }
            .sortedBy { it.label.lowercase() }
            .toList()
    }

    suspend fun refresh() {
        val loaded = withContext(Dispatchers.IO) { queryAppsSync() }
        _apps.value = loaded
    }

    fun getOrLoadBlocking(): List<TargetAppInfo> {
        val cached = _apps.value
        if (cached.isNotEmpty()) return cached
        val loaded = runCatching { queryAppsSync() }.getOrDefault(emptyList())
        if (loaded.isNotEmpty()) {
            _apps.value = loaded
        }
        return loaded
    }
}
