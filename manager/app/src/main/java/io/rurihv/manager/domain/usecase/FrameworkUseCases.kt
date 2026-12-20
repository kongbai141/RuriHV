package io.rurihv.manager.domain.usecase

import io.rurihv.manager.data.FrameworkRepository
import io.rurihv.manager.data.InstalledAppRepository
import io.rurihv.manager.domain.model.CoreFrameworkInfo
import io.rurihv.manager.domain.model.El2InsmodResult
import io.rurihv.manager.domain.model.El2LoadedModule
import io.rurihv.manager.domain.model.El2ModCallResult
import io.rurihv.manager.domain.model.InstalledRuriModule
import io.rurihv.manager.domain.model.ManagedModuleConfig
import io.rurihv.manager.domain.model.TargetAppInfo
import io.rurihv.manager.domain.model.TraceEventItem
import kotlinx.coroutines.flow.StateFlow

class ObserveCoreInfoUseCase(
    private val repository: FrameworkRepository,
) {
    operator fun invoke(): StateFlow<CoreFrameworkInfo> = repository.coreInfo
}

class RefreshFrameworkUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke() = repository.refreshAll()
}

class ClearSafeModeUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke() = repository.clearSafeMode()
}

class ObserveInstalledModulesUseCase(
    private val repository: FrameworkRepository,
) {
    operator fun invoke(): StateFlow<List<InstalledRuriModule>> = repository.installedModules
}

class ObserveEl2ModulesUseCase(
    private val repository: FrameworkRepository,
) {
    operator fun invoke(): StateFlow<List<El2LoadedModule>> = repository.el2Modules
}

class ObserveFrameworkConfigUseCase(
    private val repository: FrameworkRepository,
) {
    operator fun invoke(): StateFlow<ManagedModuleConfig> = repository.config
}

class InstallModuleBytesUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke(fileName: String, bytes: ByteArray): Result<El2InsmodResult> =
        repository.installModuleBytes(fileName, bytes)
}

class InstallModulePathUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke(filePath: String): Result<El2InsmodResult> =
        repository.installModuleFromPath(filePath)
}

class SetModuleEnabledUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke(modId: String, enabled: Boolean): El2InsmodResult =
        repository.setModuleEnabled(modId, enabled)
}

class UninstallModuleUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke(modId: String) = repository.uninstallModule(modId)
}

class ReseedBuiltinsUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke() = repository.reseedBuiltins()
}

class UnloadAllEl2ModulesUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke() = repository.unloadAllEl2Modules()
}

class SetAutoloadOnBootUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke(enabled: Boolean) = repository.setAutoloadOnBoot(enabled)
}

class SetScopeEnforcedUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke(enforced: Boolean) = repository.setScopeEnforced(enforced)
}

class SetUidAuthorizedUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke(uid: Int, authorized: Boolean) =
        repository.setUidAuthorized(uid, authorized)
}

class ObserveInstalledAppsUseCase(
    private val repository: InstalledAppRepository,
) {
    operator fun invoke(): StateFlow<List<TargetAppInfo>> = repository.apps
}

class RefreshInstalledAppsUseCase(
    private val repository: InstalledAppRepository,
) {
    suspend operator fun invoke() = repository.refresh()
}

class CallEl2ModuleUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke(modId: Int, cmd: Int, arg0: Long): El2ModCallResult =
        repository.callEl2Module(modId, cmd, arg0)
}

class ObserveEventsUseCase(
    private val repository: FrameworkRepository,
) {
    operator fun invoke(): StateFlow<List<TraceEventItem>> = repository.events
}

class PollRingEventsUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke() = repository.pollRingEvents()
}

class ClearRingEventsUseCase(
    private val repository: FrameworkRepository,
) {
    operator fun invoke() = repository.clearRingEvents()
}

class ExportBtfBundleUseCase(
    private val repository: FrameworkRepository,
) {
    suspend operator fun invoke(): String = repository.exportBtfBundle()
}

class GetVerifiedBtfSummaryUseCase(
    private val repository: FrameworkRepository,
) {
    operator fun invoke(): String = repository.verifiedBtfSummary()
}
