// SPDX-License-Identifier: GPL-2.0-only
#include <jni.h>
#include <cstdint>
#include <string>

extern "C" {

struct BridgeClient;

BridgeClient *rurihv_bridge_create(uint32_t ring_capacity);
void rurihv_bridge_destroy(BridgeClient *handle);
void rurihv_bridge_free_string(char *str_ptr);
char *rurihv_bridge_session_key_hex(const BridgeClient *handle);
char *rurihv_bridge_core_info_json(const BridgeClient *handle);
int32_t rurihv_bridge_set_scope_uids(const BridgeClient *handle,
                                      const uint32_t *uids_ptr,
                                      size_t count);
char *rurihv_bridge_resolve_module_json(const BridgeClient *handle,
                                         uint32_t tgid,
                                         uint32_t fallback_uid,
                                         const char *module_name);
char *rurihv_bridge_poll_events_json(const BridgeClient *handle, uint32_t max_items);
char *rurihv_bridge_el2_insmod_json(const BridgeClient *handle,
                                     const char *mod_name,
                                     const uint8_t *image_ptr,
                                     size_t image_len);
int32_t rurihv_bridge_el2_rmmod(const BridgeClient *handle, uint32_t mod_id);
char *rurihv_bridge_el2_lsmod_json(const BridgeClient *handle);
char *rurihv_bridge_el2_mod_call_json(const BridgeClient *handle,
                                       uint32_t mod_id,
                                       uint32_t cmd,
                                       uint64_t a0,
                                       uint64_t a1,
                                       uint64_t a2,
                                       uint64_t a3);
char *rurihv_bridge_el2_mod_call_aux_json(const BridgeClient *handle,
                                           uint32_t mod_id,
                                           uint32_t cmd,
                                           uint64_t a0,
                                           uint64_t a1,
                                           uint64_t a2,
                                           uint64_t a3,
                                           const char *aux_in_hex,
                                           uint32_t out_cap);
int32_t rurihv_bridge_sync_boot_bundle(const BridgeClient *handle,
                                       const uint8_t *bundle_ptr,
                                       size_t bundle_len);
int32_t rurihv_bridge_boot_guard_ctl(const BridgeClient *handle, uint32_t cmd);

} // extern "C"

namespace {

jstring take_rust_cstring(JNIEnv *env, char *raw, const char *fallback) {
    if (raw == nullptr) {
        return env->NewStringUTF(fallback);
    }
    jstring result = env->NewStringUTF(raw);
    rurihv_bridge_free_string(raw);
    return result;
}

} // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeCreate(JNIEnv * /*env*/,
                                                    jobject /*thiz*/,
                                                    jint ring_capacity) {
    auto *ptr = rurihv_bridge_create(static_cast<uint32_t>(ring_capacity));
    return reinterpret_cast<jlong>(ptr);
}

extern "C" JNIEXPORT void JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeDestroy(JNIEnv * /*env*/,
                                                     jobject /*thiz*/,
                                                     jlong handle) {
    rurihv_bridge_destroy(reinterpret_cast<BridgeClient *>(handle));
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeSessionKeyHex(JNIEnv *env,
                                                           jobject /*thiz*/,
                                                           jlong handle) {
    return take_rust_cstring(
        env,
        rurihv_bridge_session_key_hex(reinterpret_cast<const BridgeClient *>(handle)),
        "");
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeCoreInfoJson(JNIEnv *env,
                                                          jobject /*thiz*/,
                                                          jlong handle) {
    return take_rust_cstring(
        env,
        rurihv_bridge_core_info_json(reinterpret_cast<const BridgeClient *>(handle)),
        "{}");
}

extern "C" JNIEXPORT jint JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeSetScopeUids(JNIEnv *env,
                                                          jobject /*thiz*/,
                                                          jlong handle,
                                                          jintArray uids) {
    if (uids == nullptr) {
        return rurihv_bridge_set_scope_uids(
            reinterpret_cast<const BridgeClient *>(handle), nullptr, 0);
    }
    const jsize len = env->GetArrayLength(uids);
    if (len <= 0) {
        return rurihv_bridge_set_scope_uids(
            reinterpret_cast<const BridgeClient *>(handle), nullptr, 0);
    }
    jint *elems = env->GetIntArrayElements(uids, nullptr);
    if (elems == nullptr) {
        return -12;
    }
    int32_t rc = rurihv_bridge_set_scope_uids(
        reinterpret_cast<const BridgeClient *>(handle),
        reinterpret_cast<const uint32_t *>(elems),
        static_cast<size_t>(len));
    env->ReleaseIntArrayElements(uids, elems, JNI_ABORT);
    return rc;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeResolveModuleJson(JNIEnv *env,
                                                               jobject /*thiz*/,
                                                               jlong handle,
                                                               jint tgid,
                                                               jint fallback_uid,
                                                               jstring module_name) {
    if (module_name == nullptr) {
        return env->NewStringUTF("{\"ok\":false,\"rc\":-22,\"baseGva\":\"0x0\"}");
    }
    const char *c_mod = env->GetStringUTFChars(module_name, nullptr);
    if (c_mod == nullptr) {
        return env->NewStringUTF("{\"ok\":false,\"rc\":-12,\"baseGva\":\"0x0\"}");
    }
    char *raw = rurihv_bridge_resolve_module_json(
        reinterpret_cast<const BridgeClient *>(handle),
        static_cast<uint32_t>(tgid),
        static_cast<uint32_t>(fallback_uid),
        c_mod);
    env->ReleaseStringUTFChars(module_name, c_mod);
    return take_rust_cstring(env, raw, "{\"ok\":false,\"rc\":-19,\"baseGva\":\"0x0\"}");
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativePollEventsJson(JNIEnv *env,
                                                            jobject /*thiz*/,
                                                            jlong handle,
                                                            jint max_items) {
    return take_rust_cstring(
        env,
        rurihv_bridge_poll_events_json(reinterpret_cast<const BridgeClient *>(handle),
                                        static_cast<uint32_t>(max_items)),
        "[]");
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeEl2InsmodJson(JNIEnv *env,
                                                           jobject /*thiz*/,
                                                           jlong handle,
                                                           jstring mod_name,
                                                           jbyteArray image_bytes) {
    if (image_bytes == nullptr) {
        return env->NewStringUTF(
            "{\"ok\":false,\"rc\":-22,\"modId\":0,\"initRc\":0,\"hypVa\":\"0x0\",\"nrPages\":0,\"error\":\"null image\"}");
    }
    const jsize len = env->GetArrayLength(image_bytes);
    if (len <= 0) {
        return env->NewStringUTF(
            "{\"ok\":false,\"rc\":-22,\"modId\":0,\"initRc\":0,\"hypVa\":\"0x0\",\"nrPages\":0,\"error\":\"empty image\"}");
    }
    const char *c_name = mod_name != nullptr ? env->GetStringUTFChars(mod_name, nullptr) : nullptr;
    jbyte *c_bytes = env->GetByteArrayElements(image_bytes, nullptr);
    char *raw = nullptr;
    if (c_bytes != nullptr) {
        raw = rurihv_bridge_el2_insmod_json(reinterpret_cast<const BridgeClient *>(handle),
                                             c_name,
                                             reinterpret_cast<const uint8_t *>(c_bytes),
                                             static_cast<size_t>(len));
        env->ReleaseByteArrayElements(image_bytes, c_bytes, JNI_ABORT);
    }
    if (mod_name != nullptr && c_name != nullptr) {
        env->ReleaseStringUTFChars(mod_name, c_name);
    }
    return take_rust_cstring(
        env,
        raw,
        "{\"ok\":false,\"rc\":-12,\"modId\":0,\"initRc\":0,\"hypVa\":\"0x0\",\"nrPages\":0,\"error\":\"JNI allocation failure\"}");
}

extern "C" JNIEXPORT jint JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeEl2Rmmod(JNIEnv * /*env*/,
                                                      jobject /*thiz*/,
                                                      jlong handle,
                                                      jint mod_id) {
    return rurihv_bridge_el2_rmmod(reinterpret_cast<const BridgeClient *>(handle),
                                    static_cast<uint32_t>(mod_id));
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeEl2LsmodJson(JNIEnv *env,
                                                          jobject /*thiz*/,
                                                          jlong handle) {
    return take_rust_cstring(
        env,
        rurihv_bridge_el2_lsmod_json(reinterpret_cast<const BridgeClient *>(handle)),
        "[]");
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeEl2ModCallJson(JNIEnv *env,
                                                            jobject /*thiz*/,
                                                            jlong handle,
                                                            jint mod_id,
                                                            jint cmd,
                                                            jlong a0,
                                                            jlong a1,
                                                            jlong a2,
                                                            jlong a3) {
    return take_rust_cstring(
        env,
        rurihv_bridge_el2_mod_call_json(reinterpret_cast<const BridgeClient *>(handle),
                                         static_cast<uint32_t>(mod_id),
                                         static_cast<uint32_t>(cmd),
                                         static_cast<uint64_t>(a0),
                                         static_cast<uint64_t>(a1),
                                         static_cast<uint64_t>(a2),
                                         static_cast<uint64_t>(a3)),
        "{\"ok\":false,\"rc\":-19,\"status\":-19,\"result0\":\"0x0\",\"result1\":\"0x0\"}");
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeEl2ModCallAuxJson(JNIEnv *env,
                                                               jobject /*thiz*/,
                                                               jlong handle,
                                                               jint mod_id,
                                                               jint cmd,
                                                               jlong a0,
                                                               jlong a1,
                                                               jlong a2,
                                                               jlong a3,
                                                               jstring aux_in_hex,
                                                               jint out_cap) {
    const char *c_hex = aux_in_hex != nullptr ? env->GetStringUTFChars(aux_in_hex, nullptr) : nullptr;
    char *raw = rurihv_bridge_el2_mod_call_aux_json(
        reinterpret_cast<const BridgeClient *>(handle),
        static_cast<uint32_t>(mod_id),
        static_cast<uint32_t>(cmd),
        static_cast<uint64_t>(a0),
        static_cast<uint64_t>(a1),
        static_cast<uint64_t>(a2),
        static_cast<uint64_t>(a3),
        c_hex,
        static_cast<uint32_t>(out_cap));
    if (aux_in_hex != nullptr && c_hex != nullptr) {
        env->ReleaseStringUTFChars(aux_in_hex, c_hex);
    }
    return take_rust_cstring(
        env,
        raw,
        "{\"ok\":false,\"rc\":-19,\"status\":-19,\"result0\":\"0x0\",\"result1\":\"0x0\",\"auxOutHex\":\"\"}");
}

extern "C" JNIEXPORT jint JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeSyncBootBundle(JNIEnv *env,
                                                              jobject /*thiz*/,
                                                              jlong handle,
                                                              jbyteArray bundle_bytes) {
    if (bundle_bytes == nullptr) {
        return -22;
    }
    const jsize len = env->GetArrayLength(bundle_bytes);
    if (len <= 0) {
        return -22;
    }
    jbyte *c_bytes = env->GetByteArrayElements(bundle_bytes, nullptr);
    if (c_bytes == nullptr) {
        return -12;
    }
    int32_t rc = rurihv_bridge_sync_boot_bundle(
        reinterpret_cast<const BridgeClient *>(handle),
        reinterpret_cast<const uint8_t *>(c_bytes),
        static_cast<size_t>(len));
    env->ReleaseByteArrayElements(bundle_bytes, c_bytes, JNI_ABORT);
    return rc;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_rurihv_manager_data_RuriHvNative_nativeBootGuardCtl(JNIEnv * /*env*/,
                                                            jobject /*thiz*/,
                                                            jlong handle,
                                                            jint cmd) {
    return rurihv_bridge_boot_guard_ctl(
        reinterpret_cast<const BridgeClient *>(handle),
        static_cast<uint32_t>(cmd));
}
