package io.rurihv.manager.ui.webui

import android.webkit.JavascriptInterface
import io.rurihv.manager.data.FrameworkRepository
import io.rurihv.manager.data.InstalledAppRepository
import io.rurihv.manager.domain.model.El2LoadedModule
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

class RuriHvJsInterface(
    private val moduleId: String,
    private val repository: FrameworkRepository,
    private val installedAppRepository: InstalledAppRepository,
    private val json: Json,
) {
    private val native get() = repository.nativeBridge

    private fun cleanHexToLong(hexStr: String): Long {
        val clean = hexStr.trim().removePrefix("0x").removePrefix("0X")
        return clean.toULongOrNull(16)?.toLong() ?: clean.toLongOrNull() ?: 0L
    }

    @JavascriptInterface
    fun currentModuleId(): String = moduleId

    @JavascriptInterface
    fun currentModuleEl2Id(): Int {
        val raw = native.el2LsmodJson()
        val list = runCatching { json.decodeFromString<List<El2LoadedModule>>(raw) }
            .getOrDefault(emptyList())
        return list.firstOrNull { it.modName == moduleId }?.modId ?: 0
    }

    @JavascriptInterface
    fun sessionKeyHex(): String = native.sessionKeyHex()

    @JavascriptInterface
    fun coreInfoJson(): String = native.coreInfoJson()

    @JavascriptInterface
    fun lsmodJson(): String = native.el2LsmodJson()

    @JavascriptInterface
    fun modCallJson(modId: Int, cmd: Int, arg0Hex: String): String {
        return native.el2ModCallJson(modId = modId, cmd = cmd, a0 = cleanHexToLong(arg0Hex))
    }

    @JavascriptInterface
    fun modCallExJson(
        modId: Int,
        cmd: Int,
        arg0Hex: String,
        arg1Hex: String,
        arg2Hex: String,
        arg3Hex: String,
    ): String {
        return native.el2ModCallJson(
            modId = modId,
            cmd = cmd,
            a0 = cleanHexToLong(arg0Hex),
            a1 = cleanHexToLong(arg1Hex),
            a2 = cleanHexToLong(arg2Hex),
            a3 = cleanHexToLong(arg3Hex),
        )
    }

    @JavascriptInterface
    fun modCallAuxJson(modId: Int, cmd: Int, auxInHex: String, outCap: Int): String {
        return native.el2ModCallAuxJson(
            modId = modId,
            cmd = cmd,
            auxInHex = auxInHex,
            outCap = outCap.coerceIn(0, 4032),
        )
    }

    @JavascriptInterface
    fun resolveModuleJson(tgid: Int, fallbackUid: Int, moduleName: String): String {
        return native.resolveModuleJson(tgid, fallbackUid, moduleName.trim())
    }

    @JavascriptInterface
    fun pollEventsJson(maxItems: Int): String {
        return native.pollEventsJson(maxItems.coerceIn(1, 128))
    }

    @JavascriptInterface
    fun listInstalledAppsJson(): String {
        return json.encodeToString(installedAppRepository.getOrLoadBlocking())
    }
}
