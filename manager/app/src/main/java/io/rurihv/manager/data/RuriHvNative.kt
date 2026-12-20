package io.rurihv.manager.data

class RuriHvNative {
    private val loaded: Boolean = runCatching {
        System.loadLibrary("rurihv_bridge")
        System.loadLibrary("rurihv_jni")
        true
    }.getOrDefault(false)

    private var handle: Long = if (loaded) nativeCreate(256) else 0L

    val isAvailable: Boolean
        get() = loaded && handle != 0L

    @Synchronized
    fun sessionKeyHex(): String {
        if (!isAvailable) return ""
        return nativeSessionKeyHex(handle)
    }

    @Synchronized
    fun coreInfoJson(): String {
        if (!isAvailable) return "{}"
        return nativeCoreInfoJson(handle)
    }

    @Synchronized
    fun setScopeUids(uids: IntArray): Int {
        if (!isAvailable) return -19
        return nativeSetScopeUids(handle, uids)
    }

    @Synchronized
    fun resolveModuleJson(tgid: Int, fallbackUid: Int, moduleName: String): String {
        if (!isAvailable) return """{"ok":false,"rc":-19,"baseGva":"0x0"}"""
        return nativeResolveModuleJson(handle, tgid, fallbackUid, moduleName)
    }

    @Synchronized
    fun pollEventsJson(maxItems: Int): String {
        if (!isAvailable) return "[]"
        return nativePollEventsJson(handle, maxItems)
    }

    @Synchronized
    fun el2InsmodJson(modName: String, imageBytes: ByteArray): String {
        if (!isAvailable) {
            return """{"ok":false,"rc":-19,"modId":0,"initRc":0,"hypVa":"0x0","nrPages":0,"error":"bridge unavailable"}"""
        }
        return nativeEl2InsmodJson(handle, modName, imageBytes)
    }

    @Synchronized
    fun el2Rmmod(modId: Int): Int {
        if (!isAvailable) return -19
        return nativeEl2Rmmod(handle, modId)
    }

    @Synchronized
    fun el2LsmodJson(): String {
        if (!isAvailable) return "[]"
        return nativeEl2LsmodJson(handle)
    }

    @Synchronized
    fun el2ModCallJson(
        modId: Int,
        cmd: Int,
        a0: Long = 0L,
        a1: Long = 0L,
        a2: Long = 0L,
        a3: Long = 0L,
    ): String {
        if (!isAvailable) {
            return """{"ok":false,"rc":-19,"status":-19,"result0":"0x0","result1":"0x0"}"""
        }
        return nativeEl2ModCallJson(handle, modId, cmd, a0, a1, a2, a3)
    }

    @Synchronized
    fun el2ModCallAuxJson(
        modId: Int,
        cmd: Int,
        auxInHex: String,
        outCap: Int,
        a0: Long = 0L,
        a1: Long = 0L,
        a2: Long = 0L,
        a3: Long = 0L,
    ): String {
        if (!isAvailable) {
            return """{"ok":false,"rc":-19,"status":-19,"result0":"0x0","result1":"0x0","auxOutHex":""}"""
        }
        return nativeEl2ModCallAuxJson(handle, modId, cmd, a0, a1, a2, a3, auxInHex, outCap.coerceIn(0, 4032))
    }

    @Synchronized
    fun syncBootBundle(bundleBytes: ByteArray): Int {
        if (!isAvailable || bundleBytes.isEmpty()) return -19
        return nativeSyncBootBundle(handle, bundleBytes)
    }

    @Synchronized
    fun bootGuardCtl(cmd: Int): Int {
        if (!isAvailable) return -19
        return nativeBootGuardCtl(handle, cmd)
    }

    @Synchronized
    fun close() {
        if (handle != 0L) {
            nativeDestroy(handle)
            handle = 0L
        }
    }

    private external fun nativeCreate(ringCapacity: Int): Long

    private external fun nativeDestroy(handle: Long)

    private external fun nativeSessionKeyHex(handle: Long): String

    private external fun nativeCoreInfoJson(handle: Long): String

    private external fun nativeSetScopeUids(handle: Long, uids: IntArray): Int

    private external fun nativeResolveModuleJson(
        handle: Long,
        tgid: Int,
        fallbackUid: Int,
        moduleName: String,
    ): String

    private external fun nativePollEventsJson(handle: Long, maxItems: Int): String

    private external fun nativeEl2InsmodJson(
        handle: Long,
        modName: String,
        imageBytes: ByteArray,
    ): String

    private external fun nativeEl2Rmmod(handle: Long, modId: Int): Int

    private external fun nativeEl2LsmodJson(handle: Long): String

    private external fun nativeEl2ModCallJson(
        handle: Long,
        modId: Int,
        cmd: Int,
        a0: Long,
        a1: Long,
        a2: Long,
        a3: Long,
    ): String

    private external fun nativeEl2ModCallAuxJson(
        handle: Long,
        modId: Int,
        cmd: Int,
        a0: Long,
        a1: Long,
        a2: Long,
        a3: Long,
        auxInHex: String,
        outCap: Int,
    ): String

    private external fun nativeSyncBootBundle(handle: Long, bundleBytes: ByteArray): Int

    private external fun nativeBootGuardCtl(handle: Long, cmd: Int): Int

    companion object {
        const val BOOT_CMD_MARK_OK = 1
        const val BOOT_CMD_CLEAR_SAFE = 2
        const val BOOT_CMD_GET_STATE = 3
        const val BOOT_CMD_SIMULATE_STRIKE = 4
    }
}
