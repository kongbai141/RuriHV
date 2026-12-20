package io.rurihv.manager.domain.model

import kotlinx.serialization.Serializable

@Serializable
data class CoreFrameworkInfo(
    val abiVersion: Int = 2,
    val hardwareBacked: Boolean = false,
    val transportMode: String = "loopback_sim",
    val activeModules: Int = 0,
    val donatedPages: Int = 0,
    val s2PoolUsed: Int = 0,
    val s2PoolTotal: Int = 64,
    val watchActive: Boolean = false,
    val watchColdUid: Int = 0,
    val scopeUidCount: Int = 0,
    val watchPgdPa: String = "0x0",
    val droppedEvents: Long = 0L,
    val bootStrikes: Int = 0,
    val safeMode: Boolean = false,
    val earlyAutoloaded: Int = 0,
    val bootCompleted: Boolean = false,
)

@Serializable
data class TargetAppInfo(
    val label: String,
    val packageName: String,
    val uid: Int,
    val isSystem: Boolean = false,
)

@Serializable
data class TraceEventItem(
    val timestamp: Long = 0L,
    val threadId: String = "0x0",
    val tag: Int = 0,
    val bpId: Int = 0,
    val esrEc: Int = 0,
    val pc: String = "0x0",
    val faultAddr: String = "0x0",
    val sp: String = "0x0",
    val pstate: String = "0x0",
    val x0: String = "0x0",
    val x1: String = "0x0",
    val x2: String = "0x0",
    val x3: String = "0x0",
    val regs: List<String> = emptyList(),
    val flags: Int = 0,
    val auxHex: String = "",
    val auxAscii: String = "",
)

@Serializable
data class El2LoadedModule(
    val modId: Int = 0,
    val nrPages: Int = 0,
    val hypVa: String = "0x0",
    val initHypVa: String = "0x0",
    val hookFlags: Int = 0,
    val execPages: Int = 0,
    val modName: String = "",
) {
    fun hookSummary(): String {
        val parts = mutableListOf<String>()
        if ((hookFlags and 1) != 0) parts += "TRAP"
        if ((hookFlags and 2) != 0) parts += "S2"
        if ((hookFlags and 4) != 0) parts += "CTX"
        if ((hookFlags and 8) != 0) parts += "CALL"
        return if (parts.isEmpty()) "NONE" else parts.joinToString("|")
    }
}

@Serializable
data class ManagedModuleConfig(
    val enabledModules: Set<String> = emptySet(),
    val autoloadOnBoot: Boolean = true,
    val scopeEnforced: Boolean = false,
    val authorizedUids: Set<Int> = emptySet(),
    val seededBuiltins: Boolean = false,
    val seededVersion: Int = 0,
)

data class InstalledRuriModule(
    val id: String,
    val name: String,
    val version: String,
    val versionCode: Int,
    val author: String,
    val description: String,
    val el2RelPath: String,
    val hasWebUi: Boolean,
    val enabled: Boolean,
    val liveEl2: El2LoadedModule? = null,
)

@Serializable
data class El2InsmodResult(
    val ok: Boolean = false,
    val rc: Int = -19,
    val modId: Int = 0,
    val initRc: Int = 0,
    val hypVa: String = "0x0",
    val nrPages: Int = 0,
    val error: String = "",
)

@Serializable
data class El2ModCallResult(
    val ok: Boolean = false,
    val rc: Int = -19,
    val status: Long = -19L,
    val result0: String = "0x0",
    val result1: String = "0x0",
)
