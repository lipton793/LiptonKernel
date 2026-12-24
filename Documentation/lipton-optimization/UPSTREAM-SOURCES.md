# LiptonKernel 6.1.195 Keemun — Upstream Sources & Attribution (`UPSTREAM-SOURCES.md`)

All borrowed patches were verified directly against `git.kernel.org` or the local `android17-6.18-lts` (`6.18.67`) repository at `/srv/peridot-kernel-port/lipton-6.18.67/src`. No commit hashes or authors were inferred or fabricated.

| Local Commit | Upstream Commit / Source | Author | URL / Reference | License | 6.1.195 Adaptation | SM8635 Rationale |
|---|---|---|---|---|---|---|
| `26351bc23fee` | `20b3528682e9` (via `android17-6.18-lts` merge `bf5a4bad990a`) | Upstream Linux MM | `android17-6.18-lts` commit `bf5a4bad990a` | GPL-2.0-only | Guard placed in `get_populated_pcp_list()` before `rmqueue_bulk()`; kept `reserve_highatomic_pageblock(page, zone, order)` signature | Avoids wasted PCP refill work and excessive HIGHATOMIC block reservation under memory pressure |
| `aad96a29846a` | `a38c4b81125a` (`android17-6.18-lts`) | Mateusz Guzik `<mjguzik@gmail.com>` | `android17-6.18-lts` commit `a38c4b81125a` | GPL-2.0-only | Kept 6.1's `wait_on_bit(&inode->i_state, __I_NEW, TASK_UNINTERRUPTIBLE)` call | Prevents weakly ordered ARM64 cores (A520/A720/X4) from reading uninitialized inode fields |
| `78b8a2230da6` | `36e73538a0db` (`FROMGIT`, `android17-6.18-lts`) | Samuel Wu `<wusamuel@google.com>` | `android17-6.18-lts` commit `36e73538a0db` | GPL-2.0-only | Applied to 6.1's `for_each_pwq()` loop in `freeze_workqueues_begin()` and `thaw_workqueues()` | Reduces suspend/resume `wq->mutex` contention and `pwq` scans on Android |
| `df3c21a26854` | `8f78010b701d8fdc290063f29fefc09aaaca4085` | Eric Dumazet `<edumazet@google.com>` | `https://git.kernel.org/torvalds/c/8f78010b701d8fdc290063f29fefc09aaaca4085` | GPL-2.0-or-later | Preserved `int` return type (`return 0;`) in 6.1 `tcp_gro_complete()` | Reuses `transport_header`, caches `skb_shinfo(skb)`, removes conditional branch in `tcp4_gro_complete()` |
| `54b442fbc4c5` | `b54df61c7428ff50b21a03a53e3d580c6e84d1bf` (via `android17-6.18-lts` `d487c832facecc78158df75a96d56b7999ba1074`) | Rafael J. Wysocki `<rafael.j.wysocki@intel.com>` | `https://patch.msgid.link/2819353.mvXUDI8C0e@rafael.j.wysocki` | GPL-2.0-only | Extracted `teo_decay()` helper while keeping 6.1's util-awareness exports intact | Prevents stale sub-threshold cpuidle metrics (`< 8`) in fallback TEO governor |

## Patches Audited & Confirmed Already Present in ACK 6.1.195

| Upstream Commit | Subject | Evidence in 6.1.195 |
|---|---|---|
| `3cc3dd73c420` | `dma-buf: fix dma_fence_default_wait() signaling check` | `drivers/dma-buf/dma-fence.c:769` already checks under `spin_lock_irqsave` |
| `f06c0f82e38b` | `f2fs: fix to update user block counts in block_operations()` | `fs/f2fs/checkpoint.c:1411-1413` already updates inside `__prepare_cp_block()` |
| `2d3f59cf868b` | `scsi: ufs: core: Move __ufshcd_send_uic_cmd() outside host_lock` | `drivers/ufs/core/ufshcd.c:2529` already runs outside `host_lock` |
| `34696563461c` | `dma-buf/udmabuf: skip redundant cpu sync` | `drivers/dma-buf/udmabuf.c:77,92` already pass `DMA_ATTR_SKIP_CPU_SYNC` |
| `e26642fa333d` | `rcu/nocb: Avoid unsequenced accesses to jiffies` | `kernel/rcu/tree_nocb.h:1634` already caches `j = jiffies` |
| `ca1471c8b310` | `eventpoll: wake the next waiter when a woken waiter is killed` | `fs/eventpoll.c:1692` already contains wakeup pass-on |
| `d76da1c972cd` | `drm/syncobj: Limit the number of handles and use kvmalloc` | `drivers/gpu/drm/drm_syncobj.c:1206-1219` already enforces `DRM_SYNCOBJ_MAX_HANDLES` + `kvmalloc_array` |
| `c5f1e68340a6` | `binder: use bitmap for faster descriptor lookup` | Present in git log |
| `a4abaacdab8a` | `binder: reverse locking order in shrinker callback` | Present in git log |
| `ff7405244895` | `binder_alloc: Fix sleeping function called from invalid context` | Present in git log |
| `4f79e0b80dc6` | `binder: fix UAF caused by offsets overwrite` | Present in git log |
| `f52e7cf42862` | `arm64: lib: Optimize memcmp` (Wilco Dijkstra) | Already present; newer than `43de30d36742` |
