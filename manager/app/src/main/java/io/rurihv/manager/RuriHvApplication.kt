package io.rurihv.manager

import android.app.Application
import io.rurihv.manager.di.appModules
import org.koin.android.ext.koin.androidContext
import org.koin.core.context.startKoin

class RuriHvApplication : Application() {
    override fun onCreate() {
        super.onCreate()
        startKoin {
            androidContext(this@RuriHvApplication)
            modules(appModules)
        }
    }
}
