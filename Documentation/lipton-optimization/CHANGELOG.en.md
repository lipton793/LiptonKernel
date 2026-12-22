# Changelog (English) — LiptonKernel 6.1.195 Keemun Optimization Series

**Branch:** `lipton/6.1.195-keemun-optimization` (baseline tag: `keemun-opt-baseline` @ `5290d64765e4`)  
**Status:** Release Candidate / Experimental — **pending real POCO F6 (`peridot`) runtime verification** (not marked `stable`).

## Changes

- **Compiler / ARM64 (`22a5f75e0d8e`):** Added `CONFIG_ARM64_TUNE_CORTEX_A720` (`-mtune=cortex-a720`, ARMv8.x baseline ISA preserved) and enabled it for SM8635. Also evaluated `-mtune=cortex-x4`, `ThinLTO`, and `ThinLTO + Cortex-A720`.
- **Cryptography (`0ce65278b1d7`):** Enabled built-in ARM64 CE/NEON accelerators `CONFIG_CRYPTO_SHA1_ARM64_CE`, `CONFIG_CRYPTO_SHA3_ARM64`, `CONFIG_CRYPTO_AES_ARM64_CE_CCM`, and `CONFIG_CRYPTO_NHPOLY1305_NEON`.
- **Memory Management (`26351bc23fee`):** Backported `mm/page_alloc: don't increase highatomic reserve after pcp alloc` (upstream `20b3528682e9` via `android17-6.18-lts` `bf5a4bad990a`).
- **VFS / ARM64 Ordering (`aad96a29846a`):** Backported `fs: add missing fences to I_NEW handling` (`android17-6.18-lts` `a38c4b81125a`, Mateusz Guzik).
- **Workqueues / Suspend-Resume (`78b8a2230da6`):** Backported `workqueue: Skip non-freezable workqueues in freeze and thaw` (`android17-6.18-lts` `36e73538a0db`, Samuel Wu).
- **Network Stack (`df3c21a26854`):** Applied `tcp: gro: micro optimizations in tcp[4]_gro_complete()` (upstream `8f78010b701d8fdc290063f29fefc09aaaca4085`, Eric Dumazet).
- **Power Management / Fallback CPUIdle (`54b442fbc4c5`):** Backported `cpuidle: governors: teo: decay metrics below DECAY_SHIFT threshold` (upstream `b54df61c7428`, Rafael J. Wysocki). Note: Qualcomm `qcom-cpu-lpm.ko` overrides `teo` at runtime on POCO F6.

## Preserved Unchanged

- All LiptonKernel subsystems, KernelSU-Next 3.4.2, BORE, MGLRU (`min_ttl_ms=0`), RCU Lazy (30 s), ADIOS, UFS/F2FS tuning, `HZ=250`, TCP BBRv1, kCFI, SCS, PAC, BTI, KASLR, KPTI, SELinux Enforcing, strict `MODVERSIONS`, thermal protections, and stock OPP/voltages.
- Zero CPU/GPU/display overclocking.
