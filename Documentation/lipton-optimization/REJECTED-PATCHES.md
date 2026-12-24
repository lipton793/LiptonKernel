# LiptonKernel 6.1.195 Keemun — Rejected & Deferred Candidates (`REJECTED-PATCHES.md`)

Every candidate below was evaluated against the real `6.1.195` source tree, SM8635 hardware topology, KMI rules, and `docs/BOOT-NOTES.md` constraints.

| Candidate | Category | Reason for Rejection / Deferral |
|---|---|---|
| `HZ=1000` / `HZ=300` (vs `HZ=250`) | Scheduler / Timer | Prebuilt `vendor_dlkm` modules were compiled against `HZ=250` and fold constant `msecs_to_jiffies()` at compile time (`include/linux/jiffies.h`). Changing `HZ` shifts vendor timeouts early without tripping any genksyms CRC check. |
| `8881e1639f1f` (`sched/fair: Scan cluster before scanning LLC`) | Scheduler | SM8635 has a single shared L3 (`L3_0`) across all 8 CPUs and `CONFIG_SCHED_CLUSTER` is unset; the cluster-scan fast path would be inert. |
| `df9cd3cbf209` (`zsmalloc: do not scan for allocated objects in empty zspage`) | ZRAM / MM | Verified in `hyperos4`, `los24`, and `peridot-clo` samples: `zsmalloc.ko` and `zram.ko` are loaded from stock `system_dlkm`, and our AnyKernel3 installer is `Image`-only (`do.modules=0`). Patching in-tree `mm/zsmalloc.c` has no runtime effect on device. |
| `c928807f6f6b` (`mm/page_alloc: keep track of free highatomic`) | MM | Modifies `include/linux/mmzone.h` (`struct zone` layout), risking KMI/CRC drift on vendor-exposed memory structures. |
| `43de30d36742` (`arm64: Import latest version of Cortex Strings' memcmp`, `e823e3a`) | ARM64 lib | **Would be a regression.** `6.1.195` already carries `f52e7cf42862` (Wilco Dijkstra, Arm) with a 64B/iter SIMD loop that is up to 50% faster on large inputs. |
| `e791d00bd06c` (`f2fs: add valid block ratio not to do excessive GC for one time GC`) | F2FS | Targets zoned block devices via `gc_control->one_time`, which does not exist in `6.1.195` and does not apply to SM8635 UFS 4.0 `/data` (non-zoned). |
| `b459d8fc7a59` (`block: fix PF_BLOCK_TS/current->plug ordering in blk_finish_plug()`) | Block Layer | `PF_BLOCK_TS` and `blk_plug_invalidate_ts()` do not exist in `6.1.195`; barrier would be dead code. |
| `2d28e90a44ff` (`ASoC: qcom: audioreach: use a 32-bit container for S24_LE PCM`) | Audio | `CONFIG_SND_SOC_QCOM` is not set; Qualcomm SM8635 audio runs in out-of-tree vendor modules (`audio_dlkm`). |
| `a00053e804a5` (`mm/rmap: fix PTE table overruns during batched unmap`) | MM | `folio_unmap_pte_batch()` does not exist in `6.1.195`. |
| `a87f48135` (`sched/core: Fix cpuset_mutex double unlock in __sched_setscheduler()`) | Scheduler | Targets `kernel/sched/syscalls.c` split introduced in newer kernels; absent in `6.1.195`. |
| `e52c43403c9b` (`futex: abstract out a __futex_wake_mark() helper`) | Futex / Core | Pure refactor with no standalone performance or latency benefit in `6.1.195`. |
| `e54ca778adda` (`ext4: fix transaction overflow during writeback`) | ext4 | Depends on `ext4_meta_trans_blocks()` 4-arg folio signature rework; `6.1.195` uses pre-folio 3-arg signature. |
| `dma_fence_set_deadline()` backport from 6.18 | GPU / DMA-BUF | Adding a callback pointer to `struct dma_fence_ops` breaks KMI layout for prebuilt `kgsl`/`msm_drm` modules. |
| `4b20b07ce72f` (`cpuidle: teo: Don't count non-existent intercepts`) | CPUIdle | Depends on `6da8f9ba5a87` (skipping `tick_nohz_get_sleep_length()` upfront), which `6.1.195` does not have (`teo_select` always queries sleep length). |
| `bdeb8bba58e6` (`workqueue: Skip redundant unbound updates during CPU bringup`) | Workqueues | Depends on `wq_topo_initialized` pod-affinity refactor absent in `6.1.195`. |
| `6bacedec8` (`scsi: ufs: core: Decouple CQ sweep from request iterator in MCQ`) | UFS 4.0 | Depends on newer `blk_mq_tagset_busy_iter()` completion path not present in `6.1.195`. |
| `tcp_bbr` v3 / PLB / `lib/lz4` ABI changes / `usb_composite_dev` changes | Network / LZ4 / USB | Explicitly forbidden: previously reverted due to KMI breakage (`0811702ad17b`, `3f601d14858d`, `fba129bc9003`). |
| `CONFIG_LTO_CLANG_THIN=y` as default release config | Compiler | Built and KMI-validated as a separate experimental ZIP (`Opt-ThinLTO-A720-Exp.zip`). Kept out of default `Opt-RC` per `docs/BOOT-NOTES.md` Rule 9/13 until a 30-minute mixed-load device soak test completes (especially since `CONFIG_FRAME_WARN=0`). |
| Global `-O3`, `-Ofast`, `-ffast-math`, `-mcpu=cortex-x4` | Compiler | Excluded: `-O3`/`-Ofast` risk code bloat and kernel UB; `-mcpu=cortex-x4` could emit instructions unsupported by SM8635 Cortex-A520 cores. |
| MGLRU `min_ttl_ms > 0` | MM | Rejected: bypasses `lmkd` and triggers direct kernel OOM kills under Android memory pressure. |
| AutoFDO / LLVM BOLT | Compiler | `llvm-bolt`, `perf2bolt`, and `create_llvm_prof` are not installed on the build host, and no on-device `simpleperf` profile is available. |
| `irqaffinity` / global workqueue policy rewrite | IRQ / Workqueue | Deferred until on-device IRQ/trace histograms are collected on real POCO F6 hardware. |
| `CONFIG_CRYPTO_CRCT10DIF_ARM64_CE`, `SM3_CE`, `SM4_CE` | Crypto | `CRYPTO_CRCT10DIF` is disabled; SM3/SM4 are niche algorithms unused in standard Android FBE/TLS stacks. |
