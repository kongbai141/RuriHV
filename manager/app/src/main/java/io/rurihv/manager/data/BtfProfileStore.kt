package io.rurihv.manager.data

import android.content.Context
import kotlinx.serialization.json.Json
import java.io.File

class BtfProfileStore(
    private val context: Context,
    @Suppress("UNUSED_PARAMETER") json: Json,
) {
    fun writeVerifiedBtfBundleFile(): String {
        val storageCtx = context.createDeviceProtectedStorageContext()
        val outFile = File(storageCtx.filesDir, "rurihv_btf_bundle.json")
        val content = """
            {
              "kmiBaseline": "android17-6.18",
              "kimageBase": "0xffffffc080000000",
              "pkvmModuleOps": {
                "fixmap_map": 56,
                "fixmap_unmap": 64,
                "flush_dcache_to_poc": 104,
                "update_hfgwtr_el2": 120,
                "register_host_perm_fault_handler": 128,
                "register_default_trap_handler": 168,
                "pin_shared_mem": 248,
                "unpin_shared_mem": 256,
                "hyp_smp_processor_id": 320,
                "hyp_alloc": 392,
                "hyp_free": 400
              },
              "kcfiCallbacks": {
                "module_init": "0xf175f853",
                "default_trap_handler": "0x422f2fbf",
                "host_perm_fault_handler": "0xac9f3860",
                "dynamic_hvc_handler": "0xb92115eb"
              }
            }
        """.trimIndent()
        outFile.writeText(content)
        return outFile.absolutePath
    }
}
