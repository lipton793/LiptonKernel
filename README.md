# LiptonKernel 6.1.196 — 1.2-Kukicha

[![Linux](https://img.shields.io/badge/Linux-6.1.196%20LTS-16a34a?style=for-the-badge)](https://android.googlesource.com/kernel/common)
[![Device](https://img.shields.io/badge/Device-POCO%20F6%20(peridot)-2563eb?style=for-the-badge)](https://github.com/lipton793/LiptonKernel)
[![SoC](https://img.shields.io/badge/SoC-Snapdragon%208s%20Gen%203%20(SM8635)-7c3aed?style=for-the-badge)](https://github.com/lipton793/LiptonKernel)
[![LiptonSU](https://img.shields.io/badge/Root-LiptonSU%20(lsud1.0b)-0d9488?style=for-the-badge)](https://github.com/lipton793/LiptonSU)
[![License](https://img.shields.io/badge/License-GPL--2.0-ea580c?style=for-the-badge)](COPYING)

**LiptonKernel 1.2-Kukicha** is a performance-, latency-, and power-optimized **Android Common Kernel 6.1.196 LTS (GKI 2.0)** engineered for **Xiaomi POCO F6 (`peridot` / Qualcomm `SM8635`)**, featuring **Clang ThinLTO**, **Cortex-A720 microarchitectural tuning**, **Universal MultiABI**, and native **[LiptonSU](https://github.com/lipton793/LiptonSU)** integration out of the box.

---

## Key Features

- **Linux 6.1.196 Android Common Kernel LTS** — strict GKI 2.0 KMI & `MODVERSIONS` compliance with `0` symbol CRC regressions and full stock security (`CFI`, `KASLR`, `KPTI`, `SELinux Enforcing`).
- **Compiler & SM8635 Pipeline Tuning** — built with **Clang ThinLTO (`CONFIG_LTO_CLANG_THIN=y`)**, **ARM Cortex-A720 scheduling (`CONFIG_ARM64_TUNE_CORTEX_A720=y`)**, and hardware **ARMv8/v9 Cryptography Extensions & NEON**.
- **Core Subsystem Optimizations**:
  - Backported `mm/page_alloc` PCP `highatomic` reserve fix, VFS `I_NEW` SMP fences, `cpuidle` TEO metric decay fix, non-freezable `workqueue` suspend/resume fast-path, and `tcp_gro` micro-optimizations.
  - **BORE** CPU scheduler, **MGLRU**, **RCU Lazy**, **ADIOS** I/O scheduler, **ZRAM / UFS 4.0 / F2FS / UDFPS** optimizations, and **LiptonKernel native subsystems (`drivers/lipton/`)** including silent 3-second **Lipton Rescue Mode (LRM)**.
- **Built-in Root & Patching Ecosystem**:
  - **[LiptonSU (`V3.4.2-liptonsu.2 — lsud1.0b`)](https://github.com/lipton793/LiptonSU)** with exclusive kernel signature verification, native OverlayFS mounting, Bootloop Protect, SHA-256 IDChecker, Multi-Version Module Rollback, and kernel-enforced **One-Shot Root (`FLAG_KSU_ONE_SHOT`)**.
  - **Built-in SuSFS v2.3.0 (`CONFIG_KSU_SUSFS=y`)** compiled directly into `vmlinux`.
  - **Pre-patched KPatch-Next (`0.13.5-2`, `kpimg 0xd05`)** with automatic `/data/adb/kpm` module loading.

---

## Universal MultiABI Architecture

Different POCO F6 ROM families compile their vendor modules (`vendor_boot` / `vendor_dlkm`) against distinct ABI slices. LiptonKernel ships as a **single universal AnyKernel3 archive (`LiptonKernel-6.1.196-1.2-Kukicha.zip`)** that inspects the target ROM's ELF symbol CRCs at flash time and automatically installs the matching internal ABI build:

| Branch | ABI Profile | Target ROM Families |
|:--|:--|:--|
| `main` / `lipton/6.1.196-1.2-kukicha` | **Universal** | PixelOS, LineageOS, crDroid 13.1, Lunaris AOSP 3.14, PenguinOS 17.1 / 17.1.1, Axion OS 2.9, HyperOS 3 Global, HyperOS 4 China / CN Refined |
| `lipton/6.1.196-infinity-1.2-kukicha` | **Infinity** | Project Infinity X 4.3 |
| `lipton/6.1.196-clover-1.2-kukicha` | **Clover** | The Clover Project 4.2 & 4.3 |

---

## Documentation & Links

- **Changelog (`6.1.195 Keemun` → `6.1.196 1.2-Kukicha`):** [Telegra.ph Changelog](https://telegra.ph/LiptonKernel-From-61195-Keemun-to-61196-Kukicha-v11--Full-Changelog-12-24)
- **LiptonSU Overview & Architecture:** [Telegra.ph LiptonSU Guide](https://telegra.ph/LiptonSU--Architecture-Features-and-How-It-Works-12-24)
- **In-tree Engineering Reports:** [`Documentation/lipton-public/`](Documentation/lipton-public) & [`Documentation/lipton-optimization/`](Documentation/lipton-optimization)
- **Telegram Channel:** [https://t.me/LiptonKernel](https://t.me/LiptonKernel)
- **Support / Contact:** [https://lztlarp.t.me](https://lztlarp.t.me)

---

## Building

1. Clone this repository and link **[LiptonSU](https://github.com/lipton793/LiptonSU)**:
   ```bash
   git clone https://github.com/lipton793/LiptonKernel.git
   cd LiptonKernel
   git clone https://github.com/lipton793/LiptonSU.git KernelSU
   ln -snf ../KernelSU/kernel drivers/kernelsu
   ```
2. Build with AOSP Clang/LLVM (`LLVM=1 LLVM_IAS=1 ARCH=arm64`) using `gki_defconfig` and the target LiptonKernel config fragments (see [`Documentation/lipton-optimization/BUILD.md`](Documentation/lipton-optimization/BUILD.md)).

---

## Credits & License

Maintained by **Lipton (`lipton793`)**.
Built upon the open-source Linux Kernel, Google Android Common Kernel (`android14-6.1-lts`), Qualcomm CodeLinaro, BORE & ADIOS (`firelzrd`), SuSFS (`simonpunk`), and KernelSU / KernelSU-Next.
Released under the **GNU General Public License v2.0** — see [`COPYING`](COPYING).
