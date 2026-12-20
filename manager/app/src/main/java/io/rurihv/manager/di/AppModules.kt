package io.rurihv.manager.di

import io.rurihv.manager.data.FrameworkRepository
import io.rurihv.manager.data.El2ModuleStorage
import io.rurihv.manager.data.InstalledAppRepository
import io.rurihv.manager.data.RuriHvNative
import io.rurihv.manager.data.BtfProfileStore
import io.rurihv.manager.domain.usecase.CallEl2ModuleUseCase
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
import io.rurihv.manager.ui.viewmodel.ModulesViewModel
import io.rurihv.manager.ui.viewmodel.OverviewViewModel
import io.rurihv.manager.ui.viewmodel.ScopeViewModel
import io.rurihv.manager.ui.viewmodel.SettingsViewModel
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.serialization.json.Json
import org.koin.android.ext.koin.androidContext
import org.koin.core.module.dsl.factoryOf
import org.koin.core.module.dsl.singleOf
import org.koin.core.module.dsl.viewModelOf
import org.koin.core.qualifier.named
import org.koin.dsl.module

val applicationScopeQualifier = named("applicationScope")

val coreModule = module {
    single<CoroutineScope>(applicationScopeQualifier) {
        CoroutineScope(SupervisorJob() + Dispatchers.IO)
    }
    single {
        Json {
            ignoreUnknownKeys = true
            encodeDefaults = true
        }
    }
    singleOf(::RuriHvNative)
}

val repositoryModule = module {
    single { BtfProfileStore(androidContext(), get()) }
    single { El2ModuleStorage(androidContext(), get()) }
    single {
        InstalledAppRepository(
            context = androidContext(),
            applicationScope = get(applicationScopeQualifier),
        )
    }
    single {
        FrameworkRepository(
            nativeBridge = get(),
            profileStore = get(),
            moduleStorage = get(),
            json = get(),
            applicationScope = get(applicationScopeQualifier),
        )
    }
}

val useCaseModule = module {
    factoryOf(::ObserveCoreInfoUseCase)
    factoryOf(::RefreshFrameworkUseCase)
    factoryOf(::ClearSafeModeUseCase)
    factoryOf(::ObserveInstalledModulesUseCase)
    factoryOf(::ObserveEl2ModulesUseCase)
    factoryOf(::ObserveFrameworkConfigUseCase)
    factoryOf(::InstallModuleBytesUseCase)
    factoryOf(::InstallModulePathUseCase)
    factoryOf(::SetModuleEnabledUseCase)
    factoryOf(::UninstallModuleUseCase)
    factoryOf(::ReseedBuiltinsUseCase)
    factoryOf(::UnloadAllEl2ModulesUseCase)
    factoryOf(::SetAutoloadOnBootUseCase)
    factoryOf(::SetScopeEnforcedUseCase)
    factoryOf(::SetUidAuthorizedUseCase)
    factoryOf(::ObserveInstalledAppsUseCase)
    factoryOf(::RefreshInstalledAppsUseCase)
    factoryOf(::CallEl2ModuleUseCase)
    factoryOf(::ObserveEventsUseCase)
    factoryOf(::PollRingEventsUseCase)
    factoryOf(::ClearRingEventsUseCase)
    factoryOf(::ExportBtfBundleUseCase)
    factoryOf(::GetVerifiedBtfSummaryUseCase)
}

val viewModelModule = module {
    viewModelOf(::OverviewViewModel)
    viewModelOf(::ScopeViewModel)
    viewModelOf(::ModulesViewModel)
    viewModelOf(::SettingsViewModel)
}

val appModules = listOf(coreModule, repositoryModule, useCaseModule, viewModelModule)
