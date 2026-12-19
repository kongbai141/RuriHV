package io.rurihv.manager.data

import io.rurihv.manager.domain.model.CoreFrameworkInfo
import io.rurihv.manager.domain.model.El2InsmodResult
import io.rurihv.manager.domain.model.El2LoadedModule
import io.rurihv.manager.domain.model.El2ModCallResult
import io.rurihv.manager.domain.model.InstalledRuriModule
import io.rurihv.manager.domain.model.ManagedModuleConfig
import io.rurihv.manager.domain.model.TraceEventItem
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import java.io.File

class FrameworkRepository(
    val nativeBridge: RuriHvNative,
    private val profileStore: BtfProfileStore,
    val moduleStorage: El2ModuleStorage,
    private val json: Json,
    applicationScope: CoroutineScope,
) {
    private val _coreInfo = MutableStateFlow(CoreFrameworkInfo())
    val coreInfo: StateFlow<CoreFrameworkInfo> = _coreInfo.asStateFlow()

    private val _installedModules = MutableStateFlow<List<InstalledRuriModule>>(emptyList())
    val installedModules: StateFlow<List<InstalledRuriModule>> = _installedModules.asStateFlow()

    private val _el2Modules = MutableStateFlow<List<El2LoadedModule>>(emptyList())
    val el2Modules: StateFlow<List<El2LoadedModule>> = _el2Modules.asStateFlow()

    private val _config = MutableStateFlow(ManagedModuleConfig())
    val config: StateFlow<ManagedModuleConfig> = _config.asStateFlow()

    private val _events = MutableStateFlow<List<TraceEventItem>>(emptyList())
    val events: StateFlow<List<TraceEventItem>> = _events.asStateFlow()

    init {
        applicationScope.launch {
            val cfg = moduleStorage.ensureBuiltinsSeeded()
            _config.value = cfg
            pushScopeToKernel(cfg)
            if (cfg.autoloadOnBoot) {
                syncEnabledModulesToEl2Internal(cfg)
            }
            refreshAll()
        }
    }

    private fun pushScopeToKernel(cfg: ManagedModuleConfig) {
        if (cfg.scopeEnforced) {
            val arr = if (cfg.authorizedUids.isEmpty()) {
                intArrayOf(1) /* Non-zero sentinel so 0 authorized apps blocks all UIDs */
            } else {
                cfg.authorizedUids.sorted().toIntArray()
            }
            nativeBridge.setScopeUids(arr)
        } else {
            nativeBridge.setScopeUids(IntArray(0))
        }
    }

    private fun syncEnabledModulesToEl2Internal(cfg: ManagedModuleConfig) {
        val liveNames = decodeLiveEl2List().map { it.modName }.toSet()
        for (modId in cfg.enabledModules) {
            if (liveNames.contains(modId)) continue
            val koBytes = moduleStorage.readModuleKoBytes(modId) ?: continue
            nativeBridge.el2InsmodJson(modId, koBytes)
        }
    }

    private fun decodeLiveEl2List(): List<El2LoadedModule> {
        val raw = nativeBridge.el2LsmodJson()
        return runCatching { json.decodeFromString<List<El2LoadedModule>>(raw) }
            .getOrDefault(emptyList())
    }

    suspend fun syncEnabledModulesOnBoot() = withContext(Dispatchers.IO) {
        val cfg = moduleStorage.ensureBuiltinsSeeded()
        _config.value = cfg
        pushScopeToKernel(cfg)
        if (cfg.autoloadOnBoot) {
            syncEnabledModulesToEl2Internal(cfg)
        }
        refreshAll()
    }

    suspend fun refreshAll() = withContext(Dispatchers.IO) {
        val rawCore = nativeBridge.coreInfoJson()
        val parsedCore = runCatching { json.decodeFromString<CoreFrameworkInfo>(rawCore) }
            .getOrDefault(CoreFrameworkInfo())
        _coreInfo.value = parsedCore

        val liveList = decodeLiveEl2List()
        _el2Modules.value = liveList
        val cfg = moduleStorage.loadConfig()
        _config.value = cfg
        _installedModules.value = moduleStorage.listInstalledModules(cfg, liveList)
    }

    suspend fun installModuleBytes(fileName: String, bytes: ByteArray): Result<El2InsmodResult> =
        withContext(Dispatchers.IO) {
            val installedId = moduleStorage.installPackageBytes(fileName, bytes)
                .getOrElse { return@withContext Result.failure(it) }

            // Hot-reload into NS-EL2 immediately upon install
            val currentLive = decodeLiveEl2List().firstOrNull { it.modName == installedId }
            if (currentLive != null) {
                nativeBridge.el2Rmmod(currentLive.modId)
            }
            val koBytes = moduleStorage.readModuleKoBytes(installedId)
                ?: return@withContext Result.failure(IllegalStateException("Missing .ko payload in $installedId"))
            val rawIns = nativeBridge.el2InsmodJson(installedId, koBytes)
            val insRes = runCatching { json.decodeFromString<El2InsmodResult>(rawIns) }
                .getOrElse { El2InsmodResult(ok = false, rc = -22, error = rawIns) }

            if (insRes.ok) {
                val updated = moduleStorage.loadConfig().let {
                    it.copy(enabledModules = it.enabledModules + installedId)
                }
                moduleStorage.saveConfig(updated)
            }
            refreshAll()
            Result.success(insRes)
        }

    suspend fun installModuleFromPath(filePath: String): Result<El2InsmodResult> =
        withContext(Dispatchers.IO) {
            val file = File(filePath.trim())
            val bytes = runCatching { file.readBytes() }
                .getOrElse { return@withContext Result.failure(it) }
            installModuleBytes(file.name, bytes)
        }

    suspend fun setModuleEnabled(modId: String, enabled: Boolean): El2InsmodResult =
        withContext(Dispatchers.IO) {
            val cfg = moduleStorage.loadConfig()
            if (enabled) {
                val koBytes = moduleStorage.readModuleKoBytes(modId)
                    ?: return@withContext El2InsmodResult(
                        ok = false,
                        rc = -2,
                        error = "module .ko payload not found",
                    )
                val raw = nativeBridge.el2InsmodJson(modId, koBytes)
                val res = runCatching { json.decodeFromString<El2InsmodResult>(raw) }
                    .getOrElse { El2InsmodResult(ok = false, rc = -22, error = raw) }
                if (res.ok) {
                    moduleStorage.saveConfig(cfg.copy(enabledModules = cfg.enabledModules + modId))
                }
                refreshAll()
                res
            } else {
                val live = decodeLiveEl2List().firstOrNull { it.modName == modId }
                val rc = if (live != null) nativeBridge.el2Rmmod(live.modId) else 0
                moduleStorage.saveConfig(cfg.copy(enabledModules = cfg.enabledModules - modId))
                refreshAll()
                El2InsmodResult(ok = rc == 0, rc = rc)
            }
        }

    suspend fun uninstallModule(modId: String) = withContext(Dispatchers.IO) {
        val live = decodeLiveEl2List().firstOrNull { it.modName == modId }
        if (live != null) {
            nativeBridge.el2Rmmod(live.modId)
        }
        moduleStorage.uninstallModuleDir(modId)
        val cfg = moduleStorage.loadConfig()
        moduleStorage.saveConfig(cfg.copy(enabledModules = cfg.enabledModules - modId))
        refreshAll()
    }

    suspend fun reseedBuiltins() = withContext(Dispatchers.IO) {
        moduleStorage.seedBundledAssets()
        refreshAll()
    }

    suspend fun unloadAllEl2Modules() = withContext(Dispatchers.IO) {
        val live = decodeLiveEl2List()
        live.forEach { nativeBridge.el2Rmmod(it.modId) }
        val cfg = moduleStorage.loadConfig()
        moduleStorage.saveConfig(cfg.copy(enabledModules = emptySet()))
        refreshAll()
    }

    suspend fun setAutoloadOnBoot(enabled: Boolean) = withContext(Dispatchers.IO) {
        val updated = moduleStorage.loadConfig().copy(autoloadOnBoot = enabled)
        moduleStorage.saveConfig(updated)
        _config.value = updated
    }

    suspend fun setScopeEnforced(enforced: Boolean) = withContext(Dispatchers.IO) {
        val updated = moduleStorage.loadConfig().copy(scopeEnforced = enforced)
        moduleStorage.saveConfig(updated)
        pushScopeToKernel(updated)
        refreshAll()
    }

    suspend fun setUidAuthorized(uid: Int, authorized: Boolean) = withContext(Dispatchers.IO) {
        val cur = moduleStorage.loadConfig()
        val nextSet = if (authorized) cur.authorizedUids + uid else cur.authorizedUids - uid
        val updated = cur.copy(authorizedUids = nextSet)
        moduleStorage.saveConfig(updated)
        pushScopeToKernel(updated)
        refreshAll()
    }

    suspend fun callEl2Module(modId: Int, cmd: Int, arg0: Long): El2ModCallResult =
        withContext(Dispatchers.IO) {
            val raw = nativeBridge.el2ModCallJson(modId = modId, cmd = cmd, a0 = arg0)
            runCatching { json.decodeFromString<El2ModCallResult>(raw) }
                .getOrElse { El2ModCallResult(ok = false, rc = -22, status = -22L) }
        }

    suspend fun pollRingEvents() = withContext(Dispatchers.IO) {
        val raw = nativeBridge.pollEventsJson(64)
        val batch = runCatching { json.decodeFromString<List<TraceEventItem>>(raw) }
            .getOrDefault(emptyList())
        if (batch.isNotEmpty()) {
            _events.value = (batch.reversed() + _events.value).take(MAX_UI_EVENTS)
        }
        refreshAll()
    }

    fun clearRingEvents() {
        _events.value = emptyList()
    }

    suspend fun exportBtfBundle(): String = withContext(Dispatchers.IO) {
        profileStore.writeVerifiedBtfBundleFile()
    }

    fun verifiedBtfSummary(): String =
        "task_struct=4736B (tasks+1608, mm+1688, pid+1816, cred+2312) · mm.pgd+104 · ops[16]=perm_fault · ops[21]=default_trap"

    companion object {
        private const val MAX_UI_EVENTS = 128
    }
}
