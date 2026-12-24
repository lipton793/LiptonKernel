# LiptonKernel 6.1.195 Keemun — KMI & ABI Compatibility Report (`KMI-REPORT.md`)

**Branch:** `lipton/6.1.195-keemun-optimization`  
**Baseline reference:** `keemun-opt-baseline` (`5290d64765e4`)  
**Vermagic tail:** `SMP preempt mod_unload modversions aarch64`

## 1. Symbol Table & CRC Integrity

| Check | Baseline | `Opt-RC` (`LTO_NONE` + `-mtune=cortex-a720`) | `Opt-ThinLTO-A720-Exp` | Result |
|---|---:|---:|---:|---|
| `vmlinux.symvers` count | 15,808 | 15,808 | 15,808 | **0 added, 0 removed, 0 CRC changed** |
| `vmlinux.symvers` SHA-256 | `ce3c64e372...07bff15b` | `ce3c64e372...07bff15b` | *(exact diff = 0)* | **Byte-identical (`Opt-RC`)** |
| `Module.symvers` count | 16,180 | 16,180 | *(Image-only build)* | **0 added, 0 removed, 0 CRC changed** |
| `Module.symvers` SHA-256 | `6fe44b5fd1...52c3490` | `6fe44b5fd1...52c3490` | — | **Byte-identical (`Opt-RC`)** |

Full SHA-256 hashes:
- `vmlinux.symvers`: `ce3c64e372d1c5c2035cbfd8df89175a11dc3c5fec586265299977c007bff15b`
- `Module.symvers`: `6fe44b5fd19ea317741f018f751bf2725edd541054c8ddb3d13a55dcd52c3490`

## 2. Android GKI Symbol Lists (`src/android/`)

Checked against `Opt-RC` `vmlinux.symvers` and `Module.symvers` (identical to Baseline):

| Symbol List | Listed | In `vmlinux.symvers` | In `Module.symvers` | Missing |
|---|---:|---:|---:|---:|
| `abi_gki_aarch64_qcom` | 4,329 | 4,048 | 4,329 | **0** (281 are module exports) |
| `abi_gki_aarch64_xiaomi` | 652 | 652 | 652 | **0** |
| `abi_gki_protected_exports_aarch64` | 359 | 0 | 359 | **0** (module-only exports) |

## 3. BTF Struct Layout Comparison (`pahole -C`, Baseline vs `Opt-RC`)

Full `pahole -C` text dumps matched byte-for-byte (`IDENTICAL`) for all 16 audited vendor-exposed structures:

| Structure | Outer Size / Summary | Status |
|---|---|---|
| `task_struct` | 4800 B, 75 cachelines, 216 members | **IDENTICAL** |
| `rq` | 3840 B, 60 cachelines, 84 members | **IDENTICAL** |
| `mm_struct` | 960 B, 15 cachelines, 2 outer + flex `cpu_bitmap[]` | **IDENTICAL** |
| `vm_area_struct` | 200 B, 4 cachelines, 20 members | **IDENTICAL** |
| `zone` | 1600 B, 25 cachelines, 41 members | **IDENTICAL** |
| `pglist_data` | 9216 B, 144 cachelines, 35 members | **IDENTICAL** |
| `kmem_cache` | 256 B, 4 cachelines, 26 members | **IDENTICAL** |
| `device` | 912 B, 15 cachelines, 54 members | **IDENTICAL** |
| `fwnode_handle` | 72 B, 2 cachelines, 7 members | **IDENTICAL** |
| `sk_buff` | 248 B, 4 cachelines, 28 members | **IDENTICAL** |
| `tcp_sock` | 2359 sum members, 1 hole (4 B), 1 pad (2 B) | **IDENTICAL** |
| `dma_fence` | 64 B, 1 cacheline, 8 members | **IDENTICAL** |
| `binder_proc` | 608 B, 10 cachelines, 32 members | **IDENTICAL** |
| `inode` | 704 B, 11 cachelines, 54 members | **IDENTICAL** |
| `workqueue_struct` | 320 B, 5 cachelines, 21 members | **IDENTICAL** |
| `hrtimer_cpu_base` | 576 B, 9 cachelines, 17 members | **IDENTICAL** |

## 4. Multi-ROM Module Compatibility Gate (`lipton_kabi_check_host`)

All tested ROM module trees (`vendor_dlkm` + `system_dlkm` + `vendor_ramdisk`):

| ROM Sample | Variant | Modules | Bad | CRC Mismatch | Unresolved | Bad Vermagic | Result |
|---|---|---:|---:|---:|---:|---:|---|
| `hyperos4` | Baseline | 501 | 0 | 0 | 0 | 0 | `COMPATIBLE` |
| `hyperos4` | `cortex-a720` | 501 | 0 | 0 | 0 | 0 | `COMPATIBLE` |
| `hyperos4` | `cortex-x4` | 501 | 0 | 0 | 0 | 0 | `COMPATIBLE` |
| `hyperos4` | `thinlto-fixed` | 501 | 0 | 0 | 0 | 0 | `COMPATIBLE` |
| `hyperos4` | `Opt-RC` | 501 | 0 | 0 | 0 | 0 | `COMPATIBLE` |
| `hyperos4` | `Opt-ThinLTO-A720-Exp` | 501 | 0 | 0 | 0 | 0 | `COMPATIBLE` |
| `los24` | All 6 variants above | 460 | 0 | 0 | 0 | 0 | `COMPATIBLE` |
| `peridot-clo` | All 6 variants above | 460 | 0 | 0 | 0 | 0 | `COMPATIBLE` |

## 5. Additional Config Note (`CONFIG_INITRAMFS_SOURCE`)

`Opt-RC` was built reproducibly from `arch/arm64/configs/lipton_peridot_universal_defconfig`, which sets `CONFIG_INITRAMFS_SOURCE="/srv/peridot-kernel-port/lipton-6.1.194-rescue/initramfs/rescue.cpio.gz"` (SHA-256 `2c84e65ff3d40882bd212e8cac081f5a3e7d0407be28e8ca431070087887b0c0`, 1,028,694 B), whereas the frozen `baseline/.config` referenced `/srv/peridot-kernel-port/lipton-6.1.195-infinity-public/diag/keemun.cpio.gz` (SHA-256 `7d6e56f93953ec0f3b3a23fcacc7b57b6b149e68d25999d93bd948b4bcf34e1f`, 1,029,402 B). Verify embedded rescue initramfs behavior during first device boot test (see `BENCHMARK-PLAN.md`).
