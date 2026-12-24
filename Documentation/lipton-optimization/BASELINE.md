# LiptonKernel 6.1.195 Keemun — Frozen Baseline (`BASELINE.md`)

## 1. Git Baseline

- **Baseline branch (unchanged):** `lipton/6.1.195-public` at `c60f5b5c396e`
- **Optimization branch baseline commit:** `5290d64765e4d509b1aa35a8c401067c10f47d35` (tag `keemun-opt-baseline`)
- Captures the 8 tracked v1.1 working-tree edits already compiled into the distributed `LiptonKernel-6.1.195-Keemun-v1.1` baseline `Image`:
  `block/blk-throttle.c`, `drivers/lipton/lipton_continuity.c`, `drivers/lipton/lipton_core.c`, `drivers/misc/lipton_rescue_fb.c`, `include/linux/lipton_kernel.h`, `kernel/cgroup/cgroup.c`, `kernel/sched/core.c`, `mm/memcontrol.c`.

## 2. Baseline Artifacts & SHA-256 Checksums

Stored on server at `/srv/peridot-kernel-port/lipton-6.1.195-public/opt-artifacts/baseline/`:

| File | SHA-256 | Size |
|---|---|---:|
| `Image` | `bae10a9f175a461f193191f048dc34ddd1c53353ee2c2f0ebdf0b1c9d1b634b4` | 36,313,600 bytes |
| `vmlinux.symvers` | `ce3c64e372d1c5c2035cbfd8df89175a11dc3c5fec586265299977c007bff15b` | 15,808 symbols |
| `Module.symvers` | `6fe44b5fd19ea317741f018f751bf2725edd541054c8ddb3d13a55dcd52c3490` | 16,180 symbols |
| `.config` | `4824599f0a0b7846d4caac5c3e4f9356536d01c6e6ddecf9d04fd926ced62169` | — |
| `LiptonKernel-6.1.195-Keemun-v1.1-Baseline.zip` | `9700e2a5c6eeee2e86630ad428d7e01d0c403e7e40eb02cbdb01d514ced9e60d` | 19,001,702 bytes |

## 3. Baseline ELF Metrics (`vmlinux`, `LTO_NONE`, generic ARM64)

- `.head.text`: `0x010000` (65,536 B)
- `.text`: `0xff8988` (16,746,888 B)
- `.rodata`: `0x58edf1` (5,828,081 B)
- `.init.text`: `0x05d9e0` (383,456 B)
- `.exit.text`: `0x007978` (31,096 B)
- `.data`: `0x1dac40` (1,944,640 B)
- `.bss`: `0x0cf580` (849,280 B)

Hot function sizes:

| Symbol | Size (bytes) |
|---|---:|
| `__alloc_pages` | `0x38c` (908) |
| `binder_transaction` | `0x1b94` (7,060) |
| `f2fs_write_data_pages` | `0x9e0` (2,528) |
| `rcu_core` | `0x4b4` (1,204) |
| `select_task_rq_fair` | `0x1598` (5,528) |
| `tcp_v4_rcv` | `0x974` (2,420) |
| `try_to_wake_up` | `0x6f4` (1,780) |
| `ufshcd_queuecommand` | `0x534` (1,332) |

Largest stack frames (≥ 1024 B, `llvm-objdump` scan):

- `1824 B` `<track_throne>` (KernelSU)
- `1152 B` `<check_block>`
- `1104 B` `<lipton_sustain_tick>`
- `1056 B` `<root_remove_peer_lists>`
- `1056 B` `<root_free_rcu>`
- `1040 B` `<parse_elf_properties>`

## 4. Baseline KABI Compatibility (`lipton_kabi_check_host`)

Vermagic tail: `SMP preempt mod_unload modversions aarch64`

- `hyperos4`: `modules=501 bad=0 crc_mismatch=0 unresolved=0 bad_vermagic=0 RESULT=COMPATIBLE`
- `los24`: `modules=460 bad=0 crc_mismatch=0 unresolved=0 bad_vermagic=0 RESULT=COMPATIBLE`
- `peridot-clo`: `modules=460 bad=0 crc_mismatch=0 unresolved=0 bad_vermagic=0 RESULT=COMPATIBLE`
