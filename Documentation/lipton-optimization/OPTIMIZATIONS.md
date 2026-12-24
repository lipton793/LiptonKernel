# LiptonKernel 6.1.195 Keemun — Applied Optimizations (`OPTIMIZATIONS.md`)

All changes live on branch `lipton/6.1.195-keemun-optimization` above tag `keemun-opt-baseline` (`5290d64765e4`). Every commit is independent, built into `Image`, preserves GKI/KMI compatibility, and requires neither `LiptonManager` nor userspace daemons.

## Commit Series

### 1. `22a5f75e0d8e` — `arm64: add CONFIG_ARM64_TUNE_CORTEX_A720 and enable for SM8635`
- **Direction:** 1 (Compiler & Code Generation)
- **Files:** `arch/arm64/Kconfig`, `arch/arm64/Makefile`, `arch/arm64/configs/lipton_peridot_universal_defconfig`
- **Mechanism:** Passes `-mtune=cortex-a720` via `cc-option` while leaving baseline ARMv8.x ISA (`-march`) untouched. Optimizes instruction scheduling and alignment for SM8635's 4× Cortex-A720 sustained performance cores with zero illegal-instruction risk on Cortex-A520 cores.
- **KMI impact:** None (0 added, 0 removed, 0 CRC changed).

### 2. `0ce65278b1d7` — `arm64/configs: enable ARM64 CE/NEON crypto accelerations`
- **Direction:** 14 (Cryptography & ARM64 Acceleration)
- **Files:** `arch/arm64/configs/lipton_peridot_universal_defconfig`
- **Mechanism:** Enables built-in ARMv8/v8.2 Crypto Extensions and NEON accelerators whose parent algorithms are already `=y`:
  - `CONFIG_CRYPTO_SHA1_ARM64_CE=y`
  - `CONFIG_CRYPTO_SHA3_ARM64=y`
  - `CONFIG_CRYPTO_AES_ARM64_CE_CCM=y`
  - `CONFIG_CRYPTO_NHPOLY1305_NEON=y`
- **Why safe:** All SM8635 cores support ARMv8.2+ CE/NEON; crypto algorithms, keys, and on-disk formats are unchanged.

### 3. `26351bc23fee` — `mm/page_alloc: don't increase highatomic reserve after pcp alloc`
- **Direction:** 3 (Memory Management)
- **Files:** `mm/page_alloc.c`
- **Origin:** Upstream `20b3528682e9` (via `android17-6.18-lts` merge `bf5a4bad990a`), adapted to 6.1's `get_populated_pcp_list()` and `reserve_highatomic_pageblock(page, zone, order)` parameter order.
- **Mechanism:** Prevents futile PCP refill work under `ALLOC_HIGHATOMIC` pressure and stops over-reserving HIGHATOMIC pageblocks when pages were served from PCP lists, moving reservation strictly into `rmqueue_buddy()`.

### 4. `aad96a29846a` — `fs: add missing fences to I_NEW handling`
- **Direction:** 15 (VFS & Core Kernel / ARM64 memory ordering)
- **Files:** `fs/dcache.c`, `fs/inode.c`, `include/linux/writeback.h`
- **Origin:** `android17-6.18-lts` commit `a38c4b81125a` by Mateusz Guzik.
- **Mechanism:** Pairs `smp_wmb()` before clearing `I_NEW` in `d_instantiate_new()`, `unlock_new_inode()`, and `discard_new_inode()` with `smp_rmb()` after `wait_on_bit()` in `wait_on_inode()`. Prevents weakly ordered ARM64 cores from observing partially initialized inode state.

### 5. `78b8a2230da6` — `workqueue: Skip non-freezable workqueues in freeze and thaw`
- **Direction:** 12 & 13 (Workqueues & Power Management)
- **Files:** `kernel/workqueue.c`
- **Origin:** `android17-6.18-lts` commit `36e73538a0db` (`FROMGIT`) by Samuel Wu (Google).
- **Mechanism:** Skips workqueues without `WQ_FREEZABLE` in `freeze_workqueues_begin()` and `thaw_workqueues()`, eliminating redundant `wq->mutex` lock/unlock cycles and `pwq` iterations on every Android suspend/resume cycle.

### 6. `df3c21a26854` — `tcp: gro: micro optimizations in tcp[4]_gro_complete()`
- **Direction:** 9 (Network Stack)
- **Files:** `net/ipv4/tcp_offload.c`
- **Origin:** Upstream `8f78010b701d8fdc290063f29fefc09aaaca4085` by Eric Dumazet (Google).
- **Mechanism:** Moves `skb->inner_transport_header` store earlier to reuse loaded `skb->transport_header`, caches `skb_shinfo(skb)`, and combines `SKB_GSO_TCPV4 | (is_atomic * SKB_GSO_TCP_FIXEDID)` into one branchless update. Preserves TCP BBRv1 KMI, netfilter, and SELinux hooks.

### 7. `54b442fbc4c5` — `cpuidle: governors: teo: decay metrics below DECAY_SHIFT threshold`
- **Direction:** 13 (Power Management — fallback governor)
- **Files:** `drivers/cpuidle/governors/teo.c`
- **Origin:** Upstream `b54df61c7428ff50b21a03a53e3d580c6e84d1bf` (via `android17-6.18-lts` `d487c832facecc78158df75a96d56b7999ba1074`) by Rafael J. Wysocki (Intel).
- **Mechanism:** Adds `teo_decay()` so sub-threshold metric values (`< 1 << DECAY_SHIFT`, i.e., `< 8`) decay to `0` instead of stalling permanently. Preserves exported symbols `teo_cpu_get_util_threshold` and `teo_cpu_set_util_threshold`. On POCO F6, vendor `qcom-cpu-lpm.ko` (rating `50`) overrides `teo` (`19`) at runtime; this improves fallback governor correctness.

## Coverage Summary Across All 16 Directions

| # | Direction | Outcome |
|---|---|---|
| 1 | Compiler & Code Generation | Full matrix built (`Baseline`, `cortex-a720`, `cortex-x4`, `thinlto-fixed`, `thinlto-a720`); `CONFIG_ARM64_TUNE_CORTEX_A720=y` integrated; ThinLTO provided as separate `-Exp` artifact; AutoFDO/BOLT documented |
| 2 | CPU Scheduler | Audited BORE + `android_rvh_*` + `sched-walt.ko`; kept `HZ=250` (vendor jiffies skew); rejected cluster-scan patch (`8881e1639f1f`, shared L3) |
| 3 | Memory Management | Integrated `20b3528682e9` (`mm/page_alloc.c`); kept MGLRU `min_ttl_ms=0` (protects `lmkd`) |
| 4 | ZRAM & Swap | Audited; `zram.ko`/`zsmalloc.ko` live in stock `system_dlkm` (not replaced by Image-only AK3); existing `d0bd6fde973a` preserved |
| 5 | UFS & Block Layer | Audited; `2d3f59cf868b` already present; `b459d8fc7a59` N/A (`PF_BLOCK_TS` absent in 6.1); FUA/fsync untouched |
| 6 | F2FS & ext4 | Audited; `f06c0f82e38b` already present; `e791d00bd06c` rejected (zoned-only); `eff43231263f`/`21979fc5c619` preserved |
| 7 | GPU & KGSL | Audited open paths; `3cc3dd73c420` & `34696563461c` already present; `kgsl` closed vendor `.ko` untouched |
| 8 | Display, DRM & Touch | Audited; `d76da1c972cd` already present; no display OC/timing edits; closed vendor display/touch modules untouched |
| 9 | Network Stack | Integrated `8f78010b701d` (`net/ipv4/tcp_offload.c`); BBRv1 KMI & security hooks preserved |
| 10 | Binder & Android IPC | Audited; `c5f1e68340a6`, `a4abaacdab8a`, `ff7405244895`, `4f79e0b80dc6` already present in 6.1.195 |
| 11 | RCU | Audited; `e26642fa333d` already present; RCU Lazy 30s (`cf0a70f559cd`), NOCB, Boost preserved |
| 12 | Workqueues, IRQ & SoftIRQ | Integrated `36e73538a0db` (`kernel/workqueue.c`); `WQ_POWER_EFFICIENT_DEFAULT=y` preserved; `irqaffinity` policy unchanged without device trace data |
| 13 | Power Management | Integrated `d487c832face` (`teo.c`) + `36e73538a0db` (`workqueue.c`); documented `qcom-cpu-lpm.ko` override |
| 14 | Cryptography & ARM64 | Enabled `SHA1_ARM64_CE`, `SHA3_ARM64`, `AES_ARM64_CE_CCM`, `NHPOLY1305_NEON` built-in |
| 15 | VFS & Core Kernel | Integrated `a38c4b81125a` (`I_NEW` fences); `ca1471c8b310` (`eventpoll`) already present; `f52e7cf42862` SIMD `memcmp.S` preserved |
| 16 | Audio | Audited; `CONFIG_SND_SOC_QCOM` unset (Qualcomm SM8635 audio runs in vendor `audio_dlkm`); `2d28e90a4` N/A |
