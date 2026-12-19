package io.rurihv.manager.data

import android.content.Context
import io.rurihv.manager.domain.model.El2LoadedModule
import io.rurihv.manager.domain.model.InstalledRuriModule
import io.rurihv.manager.domain.model.ManagedModuleConfig
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import java.io.ByteArrayInputStream
import java.io.File
import java.util.zip.ZipInputStream

class El2ModuleStorage(
    private val context: Context,
    private val json: Json,
) {
    private val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
    val modulesRootDir: File = File(context.filesDir, "modules").apply { mkdirs() }

    fun loadConfig(): ManagedModuleConfig {
        val raw = prefs.getString(KEY_FRAMEWORK_CFG, null) ?: return ManagedModuleConfig()
        return runCatching { json.decodeFromString<ManagedModuleConfig>(raw) }
            .getOrDefault(ManagedModuleConfig())
    }

    fun saveConfig(cfg: ManagedModuleConfig) {
        prefs.edit().putString(KEY_FRAMEWORK_CFG, json.encodeToString(cfg)).apply()
    }

    fun ensureBuiltinsSeeded(): ManagedModuleConfig {
        var cfg = loadConfig()
        if (!cfg.seededBuiltins || cfg.seededVersion < CURRENT_SEED_VERSION) {
            seedBundledAssets()
            cfg = cfg.copy(
                seededBuiltins = true,
                seededVersion = CURRENT_SEED_VERSION,
            )
            saveConfig(cfg)
        }
        return cfg
    }

    fun seedBundledAssets() {
        val assetList = runCatching { context.assets.list("modules").orEmpty() }
            .getOrDefault(emptyArray())
        for (name in assetList) {
            if (!name.endsWith(".zip")) continue
            val bytes = runCatching {
                context.assets.open("modules/$name").use { it.readBytes() }
            }.getOrNull() ?: continue
            runCatching { installPackageBytes(name, bytes) }
        }
    }

    fun installPackageBytes(fileName: String, bytes: ByteArray): Result<String> {
        if (bytes.size < 16) {
            return Result.failure(IllegalArgumentException("Empty module archive"))
        }
        val isZip = bytes[0] == 0x50.toByte() &&
            bytes[1] == 0x4B.toByte() &&
            bytes[2] == 0x03.toByte() &&
            bytes[3] == 0x04.toByte()
        return if (isZip) {
            installZipArchive(bytes)
        } else {
            installStandaloneKo(fileName, bytes)
        }
    }

    private fun installZipArchive(zipBytes: ByteArray): Result<String> {
        val stageDir = File(context.cacheDir, "mod_stage_${System.nanoTime()}")
        stageDir.mkdirs()
        try {
            val stageCanon = stageDir.canonicalPath + File.separator
            ZipInputStream(ByteArrayInputStream(zipBytes)).use { zis ->
                var entry = zis.nextEntry
                while (entry != null) {
                    val outFile = File(stageDir, entry.name)
                    val outCanon = outFile.canonicalPath
                    if (!outCanon.startsWith(stageCanon)) {
                        throw SecurityException("Invalid zip entry path: ${entry.name}")
                    }
                    if (entry.isDirectory) {
                        outFile.mkdirs()
                    } else {
                        outFile.parentFile?.mkdirs()
                        outFile.outputStream().use { out -> zis.copyTo(out) }
                    }
                    zis.closeEntry()
                    entry = zis.nextEntry
                }
            }

            val propFile = File(stageDir, "module.prop")
            if (!propFile.isFile) {
                return Result.failure(IllegalArgumentException("Missing module.prop in .zip"))
            }
            val props = parseModuleProp(propFile.readText())
            val rawId = props["id"]?.trim().orEmpty()
            val modId = sanitizeModuleId(rawId)
            if (modId.isEmpty()) {
                return Result.failure(IllegalArgumentException("Invalid module id in module.prop"))
            }

            val destDir = File(modulesRootDir, modId)
            if (destDir.exists()) {
                destDir.deleteRecursively()
            }
            if (!stageDir.renameTo(destDir)) {
                stageDir.copyRecursively(destDir, overwrite = true)
            }
            return Result.success(modId)
        } catch (t: Throwable) {
            return Result.failure(t)
        } finally {
            if (stageDir.exists()) {
                stageDir.deleteRecursively()
            }
        }
    }

    private fun installStandaloneKo(fileName: String, koBytes: ByteArray): Result<String> {
        if (koBytes.size < 64 ||
            koBytes[0] != 0x7F.toByte() ||
            koBytes[1] != 'E'.code.toByte() ||
            koBytes[2] != 'L'.code.toByte() ||
            koBytes[3] != 'F'.code.toByte()
        ) {
            return Result.failure(IllegalArgumentException("Not a valid .zip or ELF64 .ko file"))
        }
        val stem = fileName
            .substringAfterLast('/')
            .removeSuffix(".ko")
            .removeSuffix(".o")
        val modId = sanitizeModuleId(stem).ifEmpty { "custom_el2_mod" }
        val destDir = File(modulesRootDir, modId)
        if (destDir.exists()) {
            destDir.deleteRecursively()
        }
        val el2Dir = File(destDir, "el2").apply { mkdirs() }
        val koFile = File(el2Dir, "$modId.ko")
        koFile.writeBytes(koBytes)
        File(destDir, "module.prop").writeText(
            """
            id=$modId
            name=$modId
            version=v1.0
            versionCode=1
            author=Local Import
            description=Standalone NS-EL2 ELF64 relocatable module (${koBytes.size} bytes)
            el2Module=el2/$modId.ko
            webui=false
            """.trimIndent(),
        )
        return Result.success(modId)
    }

    fun uninstallModuleDir(modId: String) {
        val clean = sanitizeModuleId(modId)
        if (clean.isEmpty()) return
        val dir = File(modulesRootDir, clean)
        if (dir.exists()) {
            dir.deleteRecursively()
        }
    }

    fun readModuleKoBytes(modId: String): ByteArray? {
        val clean = sanitizeModuleId(modId)
        if (clean.isEmpty()) return null
        val dir = File(modulesRootDir, clean)
        val propFile = File(dir, "module.prop")
        if (!propFile.isFile) return null
        val props = parseModuleProp(propFile.readText())
        val rel = props["el2Module"]?.trim().takeUnless { it.isNullOrEmpty() }
            ?: findFirstKoRelative(dir)
            ?: return null
        val koFile = File(dir, rel)
        val dirCanon = dir.canonicalPath + File.separator
        if (!koFile.isFile || !koFile.canonicalPath.startsWith(dirCanon)) return null
        return runCatching { koFile.readBytes() }.getOrNull()
    }

    fun resolveWebRootFile(modId: String, requestPath: String): File? {
        val cleanId = sanitizeModuleId(modId)
        if (cleanId.isEmpty()) return null
        val webRoot = File(File(modulesRootDir, cleanId), "webroot")
        if (!webRoot.isDirectory) return null
        val rel = requestPath.trimStart('/').ifEmpty { "index.html" }
        val target = File(webRoot, rel)
        val rootCanon = webRoot.canonicalPath + File.separator
        if (!target.isFile || !target.canonicalPath.startsWith(rootCanon)) return null
        return target
    }

    fun listInstalledModules(
        cfg: ManagedModuleConfig,
        liveEl2List: List<El2LoadedModule>,
    ): List<InstalledRuriModule> {
        val liveByName = liveEl2List.associateBy { it.modName }
        val dirs = modulesRootDir.listFiles()?.filter { it.isDirectory }.orEmpty()
        return dirs
            .mapNotNull { dir ->
                val propFile = File(dir, "module.prop")
                if (!propFile.isFile) return@mapNotNull null
                val props = parseModuleProp(propFile.readText())
                val id = sanitizeModuleId(props["id"] ?: dir.name)
                if (id.isEmpty()) return@mapNotNull null
                val el2Rel = props["el2Module"]?.trim().orEmpty().ifEmpty {
                    findFirstKoRelative(dir).orEmpty()
                }
                val hasWebUi = File(dir, "webroot/index.html").isFile
                val live = liveByName[id]
                InstalledRuriModule(
                    id = id,
                    name = props["name"]?.trim().takeUnless { it.isNullOrEmpty() } ?: id,
                    version = props["version"]?.trim().takeUnless { it.isNullOrEmpty() } ?: "v1.0",
                    versionCode = props["versionCode"]?.trim()?.toIntOrNull() ?: 1,
                    author = props["author"]?.trim().takeUnless { it.isNullOrEmpty() } ?: "Unknown",
                    description = props["description"]?.trim().orEmpty(),
                    el2RelPath = el2Rel,
                    hasWebUi = hasWebUi,
                    enabled = cfg.enabledModules.contains(id) || live != null,
                    liveEl2 = live,
                )
            }
            .sortedBy { it.id }
    }

    private fun findFirstKoRelative(modDir: File): String? {
        val el2Sub = File(modDir, "el2")
        val ko = el2Sub.listFiles()?.firstOrNull { it.isFile && (it.name.endsWith(".ko") || it.name.endsWith(".o")) }
            ?: modDir.listFiles()?.firstOrNull { it.isFile && (it.name.endsWith(".ko") || it.name.endsWith(".o")) }
            ?: return null
        return ko.relativeTo(modDir).invariantSeparatorsPath
    }

    companion object {
        private const val PREFS_NAME = "rurihv_framework_prefs"
        private const val KEY_FRAMEWORK_CFG = "framework_cfg_v2"
        private const val CURRENT_SEED_VERSION = 2

        fun parseModuleProp(content: String): Map<String, String> {
            val out = LinkedHashMap<String, String>()
            content.lineSequence().forEach { rawLine ->
                val line = rawLine.trim()
                if (line.isEmpty() || line.startsWith("#")) return@forEach
                val eq = line.indexOf('=')
                if (eq > 0) {
                    val k = line.substring(0, eq).trim()
                    val v = line.substring(eq + 1).trim()
                    out[k] = v
                }
            }
            return out
        }

        fun sanitizeModuleId(raw: String): String {
            return raw.trim()
                .replace('-', '_')
                .filter { it.isLetterOrDigit() || it == '_' || it == '.' }
                .take(48)
        }
    }
}
