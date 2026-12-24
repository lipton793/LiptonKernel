# LiptonKernel 6.1.195 Keemun — Preliminary Audit (`AUDIT.md`)

## 1. Platform & Tree Verified on Server

- **Source tree:** `/srv/peridot-kernel-port/lipton-6.1.195-public/src`
- **Baseline branch (untouched):** `lipton/6.1.195-public` (`c60f5b5c396e`)
- **Optimization branch:** `lipton/6.1.195-keemun-optimization` (baseline commit `5290d64765e4`, tag `keemun-opt-baseline`)
- **Config:** `/srv/peridot-kernel-port/lipton-6.1.195-public/out/.config` (`arch/arm64/configs/lipton_peridot_universal_defconfig`)
- **Toolchain:** Neutron clang `23.0.0git` (`12628715ce61c8db841211eb8683e2f53fa74f0b`), Neutron LLD `23.0.0`, `pahole-v1.32` (host fallback `/usr/bin/pahole` v1.25), `bpftool`, `ccache`
- **Build host:** Ubuntu x86_64 (`6.8.0-155-generic`), 4 vCPUs (Ryzen 9 5950X), 7.8 GiB RAM, 511 MiB swap, 24 GiB free on `/`
- **AutoFDO/BOLT tools present:** `llvm-profdata` (`/usr/bin/llvm-profdata`); `llvm-bolt`, `perf2bolt`, `create_llvm_prof` are **not installed**, and no on-device `simpleperf` profile was available.
- **Target hardware:** Qualcomm Snapdragon 8s Gen 3 (`SM8635`), POCO F6 (`peridot`), ARM64, 3× Cortex-A520 (CPU 0–2) + 4× Cortex-A720 (CPU 3–6) + 1× Cortex-X4 (CPU 7), shared L3 (`L3_0`), Adreno 735, UFS 4.0, KernelSU-Next 3.4.2, SELinux Enforcing.

## 2. Modified Files vs ACK `android14-6.1.195_r00` (`9025edaf034a`)

| Subsystem | Files Modified vs ACK 6.1.195 |
|---|---:|
| `arch/arm64` | 80 |
| `kernel/sched` | 35 |
| `net` | 28 |
| `drivers/cpuidle` | 16 |
| `mm` | 14 |
| `drivers/gpu/drm` | 12 |
| `drivers/input` | 10 |
| `fs/f2fs` | 10 |
| `drivers/ufs` | 9 |
| `block` | 7 |
| `drivers/cpufreq` | 8 |
| `sound` | 6 |
| `kernel/rcu` | 4 |
| `kernel/irq` | 4 |
| `crypto` | 3 |
| `fs/ext4` | 1 |
| `kernel/workqueue.c` | 1 |
| `kernel/time` | 1 |
| `drivers/android` | 0 |

## 3. Existing Optimizations & Subsystems (Excluded from Re-implementation)

- **Lipton subsystems (`drivers/lipton/`, `CONFIG_LIPTON_PUBLIC=y`):** FrameGuard, App Continuity, Predictive Launch, Sustain Engine, Storage Shield, USB ImageDrive/Gadget telemetry (`c60f5b5c396e`), Panic Engine (`ec5a9b3fcfee`), Rescue Mode (`drivers/misc/lipton_rescue_fb.c`, `05c0c7809080`–`c1671f08bd46`).
- **Scheduler:** `CONFIG_SCHED_BORE=y` (`318dc1a17f2d`), `set_load_weight()` burst_score fix (`69343d237961`), `CONFIG_SCHED_HRTICK=y`, `CONFIG_UCLAMP_TASK=y`, `CONFIG_UCLAMP_TASK_GROUP=y`, `CONFIG_ENERGY_MODEL=y`, `sysctl_sched_migration_cost = 0UL` (`5fceb59cd65a2`), `sysctl_sched_wakeup_granularity = 800000UL` (`PREEMPT`).
- **Memory & ZRAM:** `CONFIG_LRU_GEN=y`, `CONFIG_LRU_GEN_ENABLED=y`, `CONFIG_TRANSPARENT_HUGEPAGE_MADVISE=y`, `CONFIG_KFENCE_DEFERRABLE=y`, `d0bd6fde973a` (`page_cluster=0`, zstd level 1, lz4 kvmalloc), `c7de9a714d33` (`LZ4_decompress_safe` exports for HyperOS 4 CN `node_cache.ko`).
- **RCU:** `CONFIG_RCU_LAZY=y`, `cf0a70f559cd` (`LAZY_FLUSH_JIFFIES` = 30s), `CONFIG_RCU_NOCB_CPU_DEFAULT_ALL=y`, `CONFIG_RCU_BOOST=y` (delay 500 ms).
- **UFS / Block / F2FS:** `CONFIG_MQ_IOSCHED_ADIOS=y`, `CONFIG_MQ_IOSCHED_DEFAULT_ADIOS=y`, `21979fc5c619` (WB flush recheck, flash readahead, ADIOS, discard batching), `eff43231263f` (`DEF_GC_THREAD_NOGC_SLEEP_TIME` = 15 min), `7e25aa00d1e3` (duplicate `set_task_ioprio()` removed).
- **Power:** `8fbc5ab110e6` (`sync_on_suspend` default `false` for fast screen-off UDFPS), `CONFIG_WQ_POWER_EFFICIENT_DEFAULT=y`.
- **Network:** `CONFIG_TCP_CONG_BBR=y`, `CONFIG_TCP_CONG_WESTWOOD=y`, `CONFIG_DEFAULT_TCP_CONG="bbr"`, `CONFIG_BPF_JIT_ALWAYS_ON=y`, `861312614b50` / `015e9b4641a5` (QRTR NS limits raised to 512).
- **ARM64 Lib:** `f52e7cf42862` (`arm64: lib: Optimize memcmp`, Wilco Dijkstra — newer SIMD 64B/iter loop already present), `arch/arm64/lib/crc32.S` (runtime `ARM64_HAS_CRC32` alternatives already active).
- **ARM64 Crypto already built-in:** `AES_ARM64_CE`, `AES_ARM64_CE_BLK`, `CHACHA20_NEON`, `GHASH_ARM64_CE`, `POLY1305_NEON`, `POLYVAL_ARM64_CE`, `SHA256_ARM64`, `SHA2_ARM64_CE`, `SHA512_ARM64`, `SHA512_ARM64_CE`.

## 4. Device Runtime Facts & Constraints (`docs/BOOT-NOTES.md` + ROM Samples)

1. **Image-only installation (`do.modules=0`):** AnyKernel3 keeps stock `vendor_dlkm` and `system_dlkm`. Every ROM sample (`hyperos4`, `los24`, `peridot-clo`) ships `zram.ko` and `zsmalloc.ko` in `system_dlkm`, and closed Qualcomm drivers (`kgsl`, `msm_drm`, `qcom-cpu-lpm`, `sched-walt`, `audio_dlkm`, touch drivers) in `vendor_dlkm`. Patching in-tree code compiled as `=m` or replaced by vendor `.ko` modules has **no runtime effect** on Image-only flashing.
2. **`HZ=250` locked for module compatibility:** Prebuilt vendor modules fold constant `msecs_to_jiffies()` at `HZ=250`; changing to `HZ=1000` (or `HZ=300`) causes vendor module jiffies/timeouts to fire early without any genksyms CRC warning.
3. **`qcom-cpu-lpm.ko` overrides `menu`/`teo`:** Vendor LPM governor registers at rating `50`, displacing `menu` (`20`) and `teo` (`19`) after probe.
4. **`sched-walt.ko` runs via vendor hooks:** `CONFIG_SCHED_WALT` is unset in-tree; cpufreq governor on device is vendor `walt`, interacting through `android_rvh_*` hooks in `kernel/sched/fair.c`.
5. **MGLRU `min_ttl_ms` stays `0`:** Non-zero `min_ttl_ms` allows `kswapd` to invoke `out_of_memory()` directly, bypassing Android `lmkd`.
6. **`CONFIG_SND_SOC_QCOM` is unset:** Qualcomm SM8635 audio DSP/PCM runs in out-of-tree vendor modules (`audio_dlkm`), not in-tree `sound/soc/qcom/qdsp6/audioreach.c`.
7. **`CONFIG_FRAME_WARN=0`:** Stack-frame growth guard is disabled in GKI defconfig; all compiler/ThinLTO variants were therefore audited via `llvm-objdump` disassembly for frames ≥ 1024 bytes.
8. **`CONFIG_CRYPTO_MANAGER_DISABLE_TESTS=y`:** Boot-time kernel crypto self-tests are compiled out in the GKI config.
9. **Command line:** `CONFIG_CMDLINE="console=ttynull stack_depot_disable=on cgroup_disable=pressure kasan.page_alloc.sample=10 kasan.stacktrace=off kvm-arm.mode=protected bootconfig ioremap_guard"` (`CONFIG_CMDLINE_EXTEND=y`). Stock ROM cmdline adds `kasan=off` (disabling MTE at boot while keeping `CONFIG_KASAN_HW_TAGS=y` for KMI).

## 5. Previously Reverted KMI-Breaking Commits (Must Never Reintroduce)

- `fba129bc9003`: `usb: gadget: revert KMI-breaking cdev->usb_strings series`
- `3f601d14858d`: `lib/lz4: restore ACK 6.1.194 KMI LZ4 ABI and full GKI exports`
- `0811702ad17b`: `net/tcp: restore ACK 6.1.194 KMI TCP/BBRv1 ABI (revert KMI-breaking BBRv3/PLB)`
- `6a25aace8f66`: `hrtimer: restore ACK 6.1.194 KMI struct hrtimer_cpu_base and tracepoint`
- `a0243d3df555`: `module: enforce strict CONFIG_MODVERSIONS CRC checking (revert fdead9fa167d)`

## 6. Real Gaps Found for Safe Source-Level Optimization

1. No CPU microarchitecture tuning (`-mtune`) configured in `arch/arm64/Makefile` (Clang 23 supports `-mtune=cortex-a720` and `-mtune=cortex-x4`).
2. `CONFIG_LTO_NONE=y` despite `CONFIG_ARCH_SUPPORTS_LTO_CLANG_THIN=y` (evaluated experimentally with proper `-mllvm -import-instr-limit=5` preservation).
3. Missing built-in ARM64 CE/NEON crypto options: `CONFIG_CRYPTO_SHA1_ARM64_CE`, `CONFIG_CRYPTO_SHA3_ARM64`, `CONFIG_CRYPTO_AES_ARM64_CE_CCM`, `CONFIG_CRYPTO_NHPOLY1305_NEON`.
4. Missing `mm/page_alloc.c` HIGHATOMIC/PCP reserve fix (`20b3528682e9`).
5. Missing ARM64 memory-ordering fences in VFS `I_NEW` handling (`a38c4b81125a`).
6. Missing non-freezable workqueue skip in `freeze_workqueues_begin()` / `thaw_workqueues()` (`36e73538a0db`).
7. Missing `tcp[4]_gro_complete()` micro-optimizations (`8f78010b701d`).
8. Missing `teo_decay()` sub-threshold decay fix (`b54df61c7428` / `d487c832face`) in fallback TEO cpuidle governor.
