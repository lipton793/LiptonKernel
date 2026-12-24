# LiptonKernel 6.1.195 Keemun — Measured Host & Static Results (`BENCHMARK-RESULTS.md`)

> [!IMPORTANT]
> Only verifiable **host-side build, ELF, binary, stack-frame, and KMI/BTF metrics** are reported below. **Zero on-device hardware runtime benchmarks** were executed because no physical POCO F6 (`peridot`) was connected to the build host.

## 1. Compiler Variant Matrix (Pre-Patch Baseline Source + Post-Patch Finals)

Build host: 4 vCPUs (Ryzen 9 5950X), 7.8 GiB RAM, Neutron Clang `23.0.0git` + LLD `23.0.0`, `ccache` enabled.

| Variant | ThinLTO | `-mtune` | Source Commits | Build Time | `Image` Size (B) | `vmlinux` Size (B) | `.text` (hex / B) | `.text` Delta vs Baseline | `.rodata` (hex) | `.data` (hex) | `.bss` (hex) | Max Stack Frame | KMI CRC Changed |
|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Baseline | Off | generic | `5290d64765e4` | *(ref)* | 36,313,600 | ~343M | `0xff8988` (16,746,888) | 0 | `0x58edf1` | `0x1dac40` | `0x0cf580` | 1824 B | 0 |
| `cortex-a720` | Off | `cortex-a720` | `5290d64765e4` | 538 s | 36,903,424 | 342,241,816 | `0x1083988` (17,316,232) | +569,344 (+3.40%) | `0x58ee31` | `0x1dac40` | `0x0cf580` | 1824 B | 0 |
| `cortex-x4` | Off | `cortex-x4` | `5290d64765e4` | 536 s | 36,903,424 | 342,266,064 | `0x1082988` (17,312,136) | +565,248 (+3.38%) | `0x58ee51` | `0x1dac40` | `0x0cf580` | 1824 B | 0 |
| `thinlto` *(aborted)* | On (`limit=100`*) | generic | `5290d64765e4` | OOM (`pahole`) | — | — | `0x12429a0` (19,147,168) | +2,400,280 (+14.33%) | `0x5f0e99` | `0x1d8680` | `0x0ceac0` | — | 0 |
| `thinlto-fixed` | On (`limit=5`) | generic | `5290d64765e4` | 339 s | 37,427,712 | 522,883,552 | `0x10499a0` (17,078,688) | +331,800 (+1.98%) | `0x5af9e1` | `0x1da980` | `0x0ceac0` | 1824 B | 0 |
| **`Opt-RC`** | Off | `cortex-a720` | `+7 commits` | **539 s** | **36,907,520** | **342,470,936** | `0x1085988` (17,324,424) | +577,536 (+3.45%) | `0x58f221` | `0x1dbb80` | `0x0cf580` | **1824 B** | **0** |
| **`Opt-ThinLTO-A720-Exp`** | On (`limit=5`) | `cortex-a720` | `+7 commits` | **730 s** | **38,148,608** | **523,630,568** | `0x10f19a0` (17,701,280) | +954,392 (+5.70%) | `0x5afcf1` | `0x1db880` | `0x0ceac0` | **1824 B** | **0** |

*\*CLI `KBUILD_LDFLAGS="--thinlto-jobs=2"` accidentally overrode Makefile's `-mllvm -import-instr-limit=5`, inflating `.text` +14.3% and OOM-killing `pahole` at 7.0 GiB RSS. Fixed in `thinlto-fixed` and `Opt-ThinLTO-A720-Exp` via `/tmp/ld.lld-j2` wrapper.*

## 2. Hot Function Size Comparison (bytes, `llvm-nm -S`)

| Function | Baseline | `cortex-a720` | `cortex-x4` | `thinlto-fixed` | `Opt-RC` | `Opt-ThinLTO-A720-Exp` |
|---|---:|---:|---:|---:|---:|---:|
| `__alloc_pages` | `0x38c` | `0x390` | `0x390` | `0x3a8` | `0x390` | `0x3ac` |
| `binder_transaction` | `0x1b94` | `0x1b7c` | `0x1b7c` | `0x1c08` | `0x1b7c` | `0x1c0c` |
| `f2fs_write_data_pages` | `0x9e0` | `0xa08` | `0xa08` | `0xb10` | `0xa08` | `0xb48` |
| `rcu_core` | `0x4b4` | `0x4b4` | `0x4b4` | `0x510` | `0x4b4` | `0x514` |
| `select_task_rq_fair` | `0x1598` | `0x15b4` | `0x15a8` | `0x15f0` | `0x15b4` | `0x1604` |
| `tcp_v4_rcv` | `0x974` | `0x978` | `0x978` | `0xc08` | `0x978` | `0xc10` |
| `try_to_wake_up` | `0x6f4` | `0x6f8` | `0x6f8` | `0x76c` | `0x6f8` | `0x76c` |
| `ufshcd_queuecommand` | `0x534` | `0x540` | `0x540` | `0x540` | `0x540` | `0x53c` |
| `freeze_workqueues_begin` | — | — | — | — | `0xbc` | `0xbc` |
| `tcp_gro_complete` | — | — | — | — | `0x60` | `0x60` |

## 3. Built-In ARM64 CE/NEON Crypto Verification (`Opt-RC`)

Verified linked inside `final/Image` and `vmlinux`:
- Symbols: `sha1_ce_transform`, `sha3_ce_transform`, `ce_aes_ccm_encrypt`, `ghash_ce_mod_init`, `crc32_le_base`
- Driver strings: `sha1-ce`, `sha3-256-ce`, `ccm-aes-ce`, `nhpoly1305-neon`

## 4. On-Device Verification Status

- **Device boot test:** `Not verified` (no POCO F6 connected)
- **P95/P99 latency, FPS/frame-pacing, `cyclictest`, `fio`, `iperf3`, power/suspend-resume drain:** `Not verified`
- **Crypto runtime self-tests (`CONFIG_CRYPTO_MANAGER_DISABLE_TESTS=y`):** `Not verified`
- **ThinLTO 30-min mixed-load soak test:** `Not verified`
