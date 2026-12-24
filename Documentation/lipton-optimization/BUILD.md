# LiptonKernel 6.1.195 Keemun — Build & Packaging Guide (`BUILD.md`)

## 1. Prerequisites & Toolchain

Verified build environment:
- **Source:** `/srv/peridot-kernel-port/lipton-6.1.195-public/src` on branch `lipton/6.1.195-keemun-optimization`
- **Compiler:** Neutron clang `23.0.0git` + Neutron LLD `23.0.0` (`/srv/peridot-kernel-port/lipton-neutron-30062026.UoiOHU/bin`)
- **BTF:** `pahole-v1.32` (`/srv/peridot-kernel-port/toolchains/pahole-v1.32/bin`)
- **Cache:** `ccache`

```bash
export BASE=/srv/peridot-kernel-port/lipton-6.1.195-public
export PATH="$BASE/../lipton-neutron-30062026.UoiOHU/bin:$BASE/../toolchains/pahole-v1.32/bin:$PATH"
export LD_LIBRARY_PATH="$BASE/../toolchains/pahole-v1.32/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export ARCH=arm64 LLVM=1 LLVM_IAS=1 KBUILD_BUILD_USER=build KBUILD_BUILD_HOST=localhost
export CCACHE_BASEDIR="$BASE" CCACHE_NOHASHDIR=1
```

## 2. Building `Opt-RC` (`LTO_NONE` + `-mtune=cortex-a720` + 7 Commits)

```bash
make -C src O="$PWD/out-opt-rc" lipton_peridot_universal_defconfig
make -C src O="$PWD/out-opt-rc" CC="ccache clang" -j4 Image modules
```

## 3. Building `Opt-ThinLTO-A720-Exp` (Experimental ThinLTO Variant)

> [!WARNING]
> **Do NOT pass `KBUILD_LDFLAGS="..."` on the `make` command line.** Doing so overrides Makefile `+=` assignments and drops `-mllvm -import-instr-limit=5`, inflating `.text` by +14.3% and OOM-killing `pahole` on 8 GiB hosts. Use a linker wrapper to pass `--thinlto-jobs=2` safely.

```bash
cat > /tmp/ld.lld-j2 <<'EOF'
#!/usr/bin/env bash
for a in "$@"; do
  if [ "$a" = "--version" ] || [ "$a" = "-v" ]; then
    exec ld.lld "$@"
  fi
done
exec ld.lld --thinlto-jobs=2 "$@"
EOF
chmod +x /tmp/ld.lld-j2

make -C src O="$PWD/out-opt-tl" lipton_peridot_universal_defconfig
src/scripts/config --file "$PWD/out-opt-tl/.config" -d LTO_NONE -e LTO_CLANG_THIN
make -C src O="$PWD/out-opt-tl" olddefconfig
make -C src O="$PWD/out-opt-tl" CC="ccache clang" LD="/tmp/ld.lld-j2" -j4 Image
```

## 4. KMI & ROM Compatibility Gate

```bash
/srv/peridot-kernel-port/lipton-compat/lipton_kabi_check_host \
  -k out-opt-rc/vmlinux.symvers \
  -v 'SMP preempt mod_unload modversions aarch64' \
  -m vendor_dlkm=/srv/peridot-kernel-port/compat-audit/samples/hyperos4/vendor_dlkm \
  -m system_dlkm=/srv/peridot-kernel-port/compat-audit/samples/hyperos4/system_dlkm \
  -m vendor_ramdisk=/srv/peridot-kernel-port/compat-audit/samples/hyperos4/rd
```

## 5. AutoFDO / BOLT Status

- `llvm-profdata` is present (`/usr/bin/llvm-profdata`), but `llvm-bolt`, `perf2bolt`, and `create_llvm_prof` are **not installed** on the server and no real on-device `simpleperf` profile exists.
- AutoFDO and BOLT builds were therefore **not fabricated**. Collect a real `simpleperf` profile on POCO F6 per `BENCHMARK-PLAN.md` §5 before attempting PGO/AutoFDO.

## 6. Reproducible Defconfig Delta vs Baseline

`Opt-RC` differs from `baseline/.config` by the 5 intended optimization flags plus `CONFIG_INITRAMFS_SOURCE` (defconfig points to `lipton-6.1.194-rescue/initramfs/rescue.cpio.gz` while the frozen `baseline/.config` pointed to `lipton-6.1.195-infinity-public/diag/keemun.cpio.gz`):
- `CONFIG_ARM64_TUNE_CORTEX_A720=y`
- `CONFIG_CRYPTO_NHPOLY1305_NEON=y`
- `CONFIG_CRYPTO_SHA1_ARM64_CE=y`
- `CONFIG_CRYPTO_SHA3_ARM64=y`
- `CONFIG_CRYPTO_AES_ARM64_CE_CCM=y`
- `CONFIG_INITRAMFS_SOURCE` (documented above; see `KMI-REPORT.md` §5)
