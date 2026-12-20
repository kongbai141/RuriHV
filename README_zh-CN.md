# RuriHV
<img align="right" src="docs/RuriHV_Full.png" width="280" alt="RuriHV Banner">

[English](./README.md) | **简体中文**

面向 **Android GKI 2.0（`android17-6.18`，`pKVM`）** 的模块化 **ARMv9-A 非安全态 EL2（`NS-EL2`）** 虚拟机扩展框架。

[![GKI 构建](https://img.shields.io/github/actions/workflow/status/kongbai141/RuriHV/build-gki.yml?label=GKI%20Build&logo=linux&color=ec4899)](https://github.com/kongbai141/RuriHV/actions/workflows/build-gki.yml)
[![管理器构建](https://img.shields.io/github/actions/workflow/status/kongbai141/RuriHV/build-manager.yml?label=Manager%20CI&logo=android&color=f472b6)](https://github.com/kongbai141/RuriHV/actions/workflows/build-manager.yml)
![架构: ARMv9-A EL2](https://img.shields.io/badge/Arch-ARMv9--A%20NS--EL2-db2777)
[![内核许可证: GPL v2](https://img.shields.io/badge/Kernel%20License-GPL%20v2-orange.svg?logo=gnu)](./LICENSE)

---

## 特性

1. **动态 NS-EL2 `.ko` 模块系统**：无需重编内核，支持在运行时将无宿主依赖的 ARM64 `ELF64 ET_REL` 模块直接重定位映射进 `NS-EL2`（`TTBR0_EL2`），强制执行 **`W^X` 页权限隔离**（`PAGE_HYP_EXEC` / `RO` / `RW`）与 **ARMv9 `BTI`** 落点指令校验。
2. **可插拔 Hypervisor 钩子总线（[`uapi/el2_module.h`](./uapi/el2_module.h)）**：
   - 低异常级同步异常拦截（`register_trap_hook`）与一键 EL1 异常反射。
   - Host Stage-2 页权限异常路由（`register_s2_perm_hook`），内置 `FEAT_ATS1A`（`AT S1E1A`）兼容 Android `--execute-only`（XOM）只执行代码段。
   - 按目标 `PGD` / 冷启动 `UID` 过滤的上下文切换通知（`register_ctx_switch_hook`），空闲态零额外陷入开销。
   - 支持 4 寄存器及 `4032` 字节双向共享页缓冲区的模块 RPC（`register_call_hook` / `RURIHV_PR_EL2_MOD_CALL`）、64 页 Stage-2 物理连续页池、256 槽无锁 SPSC 事件环以及硬件周期级 `CNTVOFF_EL2` 耗时补偿引擎。
3. **无节点 `prctl` 通信与应用作用域（Scope）**：在原厂 `SELinux Enforcing` 下通过 `prctl(0x52555249)`（`'RURI'`）通信，不创建任何 `/dev` 或 `sysfs` 设备节点，内置内核级应用 UID 授权白名单。
4. **无 Root 早期启动加载器与连续 3 次启动失败防砖安全模式**：无需任何 Root 管理器或 `/data/adb` 脚本，Direct-Boot 管理器可将已启用的 NS-EL2 `.ko` 模块、`sepolicy.rule` 及伴生生命周期脚本（`post-fs-data.sh` / `service.sh`）同步至内核早期启动包并在 `zygote` 启动前自动加载；连续 **3 次启动失败**（含内核崩溃重启与 `zygote` 连续软重启）自动锁定 **安全模式（Safe Mode）** 并禁用全部模块防止变砖。
5. **Compose 管理器、WebUI 容器与静态 CLI**：Material 3 设计的 Android 管理器（`io.rurihv.manager`），支持 `.zip` / `.ko` 模块热安装卸载及 `window.rurihv` 模块 WebUI 面板，配套零依赖静态命令行工具 `rurictl`。

---

## 兼容状态

- **官方支持 GKI 基线**：Android GKI 2.0 **`android17-6.18`**（`Linux 6.18`，`4K` 页大小，已开启 `CONFIG_KVM=y` / `pKVM`）。
- **处理器架构**：`arm64-v8a`（以 `NS-EL2` 引导的 **ARMv8.6-A / ARMv9-A** 设备，支持 `FEAT_BTI` 与 `FEAT_ATS1A`）。
- **集成形态**：GKI 内核内置模式（`CONFIG_RURIHV=y`，推荐）或 Android DDK 外部可加载模块（`rurihv.ko`，`CONFIG_RURIHV=m`）。

---

## GKI 内核集成与编译

RuriHV 提供 **3 种标准 GKI 集成方式**：

### 1. `setup.sh` 一键集成（推荐自定义内核树使用）

在 GKI 内核工作区根目录（包含 `common/` 或 `drivers/`）执行：

```bash
curl -LSs "https://raw.githubusercontent.com/kongbai141/RuriHV/main/kernel/setup.sh" | sh -s
```

或使用本地克隆的仓库：

```bash
./RuriHV/kernel/setup.sh
# 一键清理还原内核源码树：
./RuriHV/kernel/setup.sh --cleanup
```

### 2. 独立 `.patch` 补丁直打（零脚本依赖）

直接在 `android17-6.18` 的 `common/` 内核源码目录打入单文件完整补丁：

```bash
cd common
git apply /path/to/RuriHV/patches/android17-6.18-rurihv-standalone.patch
cat /path/to/RuriHV/patches/gki_defconfig.fragment >> arch/arm64/configs/gki_defconfig
```

（若通过软链接挂载 `drivers/rurihv` -> `RuriHV/kernel`，可仅打最小钩子补丁 [`patches/android17-6.18-gki-hooks.patch`](./patches/android17-6.18-gki-hooks.patch)。）

### 3. 独立 GKI 编译与 AnyKernel3 / 通用 `boot.img` 打包脚本

```bash
# 基于本地已有 AOSP android17-6.18 common/ 源码编译并打包 AnyKernel3 + 通用 boot.img：
./scripts/build_gki.sh --kernel-dir /path/to/common --pack-anykernel --pack-bootimg

# 自动拉取官方 AOSP android17-6.18 源码并打包（--boot-only-compat 适配单刷 boot 兼容原厂 system_dlkm）：
./scripts/build_gki.sh --clone --branch android17-6.18 --pack-anykernel --boot-only-compat
```

产物输出至 `dist/gki/`：
- `Image`、`Image.gz`、`Image.lz4`
- `RuriHV-GKI-android17-6.18-AnyKernel3.zip`
- `boot-Image.img`、`boot-gz.img`、`boot-lz4.img`（标准 AOSP `mkbootimg --header_version 4` 通用镜像）

### Android DDK 外部模块构建（`rurihv.ko`）

```bash
./kernel/build-lkm.sh android17-6.18
```

---

## 编译示例模块、CLI 与管理器 APK

```bash
# 1) 编译示例 NS-EL2 模块包 (hello-el2.zip) 并执行重定位与 W^X/BTI 预检
python3 modules/pack_modules.py
python3 tools/audit_el2_modules.py

# 2) 编译 Rust JNI 桥接库 (librurihv_bridge.so)
cargo build --release --target aarch64-linux-android --manifest-path bridge/Cargo.toml
mkdir -p manager/app/src/main/jniLibs/arm64-v8a
cp bridge/target/aarch64-linux-android/release/librurihv_bridge.so \
   manager/app/src/main/jniLibs/arm64-v8a/librurihv_bridge.so

# 3) 编译 RuriHV 管理器 APK
cd manager && ./gradlew assembleRelease

# 4) 编译静态 ARM64 命令行工具 (rurictl)
$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android28-clang \
  -std=c11 -static -O2 -Wall -Wextra tools/rurictl.c -o dist/rurictl
```

---

## 命令行快速使用（`rurictl`）

```bash
adb push dist/rurictl /data/local/tmp/rurictl
adb shell chmod +x /data/local/tmp/rurictl

adb shell su -c "/data/local/tmp/rurictl info"
adb shell su -c "/data/local/tmp/rurictl insmod /data/local/tmp/hello_el2.ko"
adb shell su -c "/data/local/tmp/rurictl lsmod"
adb shell su -c "/data/local/tmp/rurictl call 1 0"
adb shell su -c "/data/local/tmp/rurictl rmmod 1"
```

---

## 文档导航

- [NS-EL2 模块与 WebUI 开发指南](./docs/MODULE_SDK.md)
- [AI / LLM 编程代理指南（`AGENTS.md`）](./AGENTS.md)
- [贡献指南](./CONTRIBUTING.md)

---

## 许可证

- 目录 [`kernel/`](./kernel) 与 [`patches/`](./patches) 下所有文件遵循 [**GPL-2.0-only**](./LICENSE)。
- 其余用户态与工具组件（`bridge/`、`manager/`、`tools/`、`samples/`、`modules/`）遵循 **GPL-2.0-only / GPL-3.0-or-later** 兼容协议。
