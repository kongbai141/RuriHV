package io.rurihv.manager.ui.viewmodel

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import io.rurihv.manager.domain.model.CoreFrameworkInfo
import io.rurihv.manager.domain.model.El2InsmodResult
import io.rurihv.manager.domain.model.El2LoadedModule
import io.rurihv.manager.domain.model.InstalledRuriModule
import io.rurihv.manager.domain.model.ManagedModuleConfig
import io.rurihv.manager.domain.model.TargetAppInfo
import io.rurihv.manager.domain.model.TraceEventItem
import io.rurihv.manager.domain.usecase.ClearRingEventsUseCase
import io.rurihv.manager.domain.usecase.ClearSafeModeUseCase
import io.rurihv.manager.domain.usecase.ExportBtfBundleUseCase
import io.rurihv.manager.domain.usecase.GetVerifiedBtfSummaryUseCase
import io.rurihv.manager.domain.usecase.InstallModuleBytesUseCase
import io.rurihv.manager.domain.usecase.InstallModulePathUseCase
import io.rurihv.manager.domain.usecase.ObserveCoreInfoUseCase
import io.rurihv.manager.domain.usecase.ObserveEl2ModulesUseCase
import io.rurihv.manager.domain.usecase.ObserveEventsUseCase
import io.rurihv.manager.domain.usecase.ObserveFrameworkConfigUseCase
import io.rurihv.manager.domain.usecase.ObserveInstalledAppsUseCase
import io.rurihv.manager.domain.usecase.ObserveInstalledModulesUseCase
import io.rurihv.manager.domain.usecase.PollRingEventsUseCase
import io.rurihv.manager.domain.usecase.RefreshFrameworkUseCase
import io.rurihv.manager.domain.usecase.RefreshInstalledAppsUseCase
import io.rurihv.manager.domain.usecase.ReseedBuiltinsUseCase
import io.rurihv.manager.domain.usecase.SetAutoloadOnBootUseCase
import io.rurihv.manager.domain.usecase.SetModuleEnabledUseCase
import io.rurihv.manager.domain.usecase.SetScopeEnforcedUseCase
import io.rurihv.manager.domain.usecase.SetUidAuthorizedUseCase
import io.rurihv.manager.domain.usecase.UninstallModuleUseCase
import io.rurihv.manager.domain.usecase.UnloadAllEl2ModulesUseCase
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch

class OverviewViewModel(
    observeCoreInfo: ObserveCoreInfoUseCase,
    observeInstalledModules: ObserveInstalledModulesUseCase,
    observeEl2Modules: ObserveEl2ModulesUseCase,
    private val refreshFramework: RefreshFrameworkUseCase,
    private val clearSafeModeUseCase: ClearSafeModeUseCase,
) : ViewModel() {
    val coreInfo: StateFlow<CoreFrameworkInfo> = observeCoreInfo()
    val installedModules: StateFlow<List<InstalledRuriModule>> = observeInstalledModules()
    val el2Modules: StateFlow<List<El2LoadedModule>> = observeEl2Modules()

    fun refresh() {
        viewModelScope.launch {
            refreshFramework()
        }
    }

    fun clearSafeMode() {
        viewModelScope.launch {
            clearSafeModeUseCase()
        }
    }
}

class ScopeViewModel(
    observeConfig: ObserveFrameworkConfigUseCase,
    observeInstalledApps: ObserveInstalledAppsUseCase,
    private val refreshInstalledApps: RefreshInstalledAppsUseCase,
    private val setScopeEnforcedUseCase: SetScopeEnforcedUseCase,
    private val setUidAuthorizedUseCase: SetUidAuthorizedUseCase,
) : ViewModel() {
    val config: StateFlow<ManagedModuleConfig> = observeConfig()
    val installedApps: StateFlow<List<TargetAppInfo>> = observeInstalledApps()

    fun refreshApps() {
        viewModelScope.launch {
            refreshInstalledApps()
        }
    }

    fun setScopeEnforced(enforced: Boolean) {
        viewModelScope.launch {
            setScopeEnforcedUseCase(enforced)
        }
    }

    fun toggleUidAuthorized(uid: Int, authorized: Boolean) {
        viewModelScope.launch {
            setUidAuthorizedUseCase(uid, authorized)
        }
    }
}

class ModulesViewModel(
    observeInstalledModules: ObserveInstalledModulesUseCase,
    private val refreshFramework: RefreshFrameworkUseCase,
    private val installModuleBytesUseCase: InstallModuleBytesUseCase,
    private val installModulePathUseCase: InstallModulePathUseCase,
    private val setModuleEnabledUseCase: SetModuleEnabledUseCase,
    private val uninstallModuleUseCase: UninstallModuleUseCase,
    private val reseedBuiltinsUseCase: ReseedBuiltinsUseCase,
) : ViewModel() {
    val modules: StateFlow<List<InstalledRuriModule>> = observeInstalledModules()

    fun refresh() {
        viewModelScope.launch {
            refreshFramework()
        }
    }

    fun installFromBytes(
        fileName: String,
        bytes: ByteArray,
        onComplete: (Result<El2InsmodResult>) -> Unit,
    ) {
        viewModelScope.launch {
            val res = installModuleBytesUseCase(fileName, bytes)
            onComplete(res)
        }
    }

    fun installFromPath(
        filePath: String,
        onComplete: (Result<El2InsmodResult>) -> Unit,
    ) {
        viewModelScope.launch {
            val res = installModulePathUseCase(filePath)
            onComplete(res)
        }
    }

    fun setEnabled(
        modId: String,
        enabled: Boolean,
        onComplete: (El2InsmodResult) -> Unit,
    ) {
        viewModelScope.launch {
            val res = setModuleEnabledUseCase(modId, enabled)
            onComplete(res)
        }
    }

    fun uninstall(modId: String) {
        viewModelScope.launch {
            uninstallModuleUseCase(modId)
        }
    }

    fun reseedBuiltins() {
        viewModelScope.launch {
            reseedBuiltinsUseCase()
        }
    }
}

class SettingsViewModel(
    observeConfig: ObserveFrameworkConfigUseCase,
    observeEvents: ObserveEventsUseCase,
    getVerifiedBtfSummary: GetVerifiedBtfSummaryUseCase,
    private val setAutoloadOnBootUseCase: SetAutoloadOnBootUseCase,
    private val unloadAllEl2ModulesUseCase: UnloadAllEl2ModulesUseCase,
    private val pollRingEventsUseCase: PollRingEventsUseCase,
    private val clearRingEventsUseCase: ClearRingEventsUseCase,
    private val exportBtfBundleUseCase: ExportBtfBundleUseCase,
) : ViewModel() {
    val config: StateFlow<ManagedModuleConfig> = observeConfig()
    val events: StateFlow<List<TraceEventItem>> = observeEvents()
    val btfSummary: String = getVerifiedBtfSummary()

    fun setAutoloadOnBoot(enabled: Boolean) {
        viewModelScope.launch {
            setAutoloadOnBootUseCase(enabled)
        }
    }

    fun unloadAllModules() {
        viewModelScope.launch {
            unloadAllEl2ModulesUseCase()
        }
    }

    fun pollRing() {
        viewModelScope.launch {
            pollRingEventsUseCase()
        }
    }

    fun clearRing() {
        clearRingEventsUseCase()
    }

    fun exportVerifiedBundle(onComplete: (String) -> Unit) {
        viewModelScope.launch {
            val path = exportBtfBundleUseCase()
            onComplete(path)
        }
    }
}
