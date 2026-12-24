# LiptonKernel 6.1.195 Keemun — Security & Stability Review (`SECURITY-REVIEW.md`)

## 1. Security Mitigations Preserved (Unchanged vs Baseline)

| Mitigation | Config / State |
|---|---|
| Clang kCFI (strict) | `CONFIG_CFI_CLANG=y`, `# CONFIG_CFI_PERMISSIVE is not set` |
| Shadow Call Stack (dynamic) | `CONFIG_SHADOW_CALL_STACK=y`, `CONFIG_DYNAMIC_SCS=y` |
| Pointer Authentication (PAC) | `CONFIG_ARM64_PTR_AUTH=y`, `CONFIG_ARM64_PTR_AUTH_KERNEL=y` |
| Branch Target Identification (BTI) | `CONFIG_ARM64_BTI=y` |
| KASLR | `CONFIG_RANDOMIZE_BASE=y`, `CONFIG_RANDOMIZE_KSTACK_OFFSET=y` |
| KPTI | `CONFIG_UNMAP_KERNEL_AT_EL0=y` |
| SELinux | `CONFIG_SECURITY_SELINUX=y`, `CHECKREQPROT_VALUE=0` (Enforcing) |
| Strict module CRC checking | `CONFIG_MODVERSIONS=y` (`a0243d3df555` preserved) |
| BPF JIT hardening / always-on | `CONFIG_BPF_JIT_ALWAYS_ON=y`, `CONFIG_BPF_JIT_DEFAULT_ON=y` |
| Data integrity | FUA, `fsync`, barriers, dm-verity/fscrypt formats untouched |
| Hardware / Thermal protections | No OPP, voltage, thermal cap, or overclocking changes |

## 2. ARM64 Errata Audit (SM8635: Cortex-A520 / A720 / X4)

Comparing `arch/arm64/Kconfig` and `.config` against `android17-6.18-lts` (`6.18.67`):

- **Cortex-A520:** `CONFIG_ARM64_ERRATUM_2966298=y` (speculative unprivileged load) — enabled.
- **Cortex-A720:** `CONFIG_ARM64_ERRATUM_2738461=y` (AMEVCNTR00), `3194386=y` (`3456091`), `3821522=y` (`4689339`), `4118414=y` — enabled.
- **Cortex-X4:** `CONFIG_ARM64_ERRATUM_3194386=y`, `4118414=y` — enabled.
- No missing A520/A720/X4 errata were found in `6.18.67` relative to `6.1.195`.

## 3. Stability / Correctness Fixes Integrated

- **`aad96a29846a` (`fs: add missing fences to I_NEW handling`):** Closes a weak-memory-ordering race on ARM64 where a reader waiting on `I_NEW` could observe uninitialized inode fields.
- **`26351bc23fee` (`mm/page_alloc: don't increase highatomic reserve after pcp alloc`):** Prevents unnecessary HIGHATOMIC pageblock over-reservation that can distort zone watermarks under heavy memory pressure.
- **`54b442fbc4c5` (`cpuidle: teo: teo_decay()`):** Fixes permanently stuck sub-threshold governor counters.

## 4. Pre-existing Configuration Observations (Documented, Not Weakened)

1. **`CONFIG_FRAME_WARN=0`:** Build-time stack-frame size warnings are disabled in GKI defconfig. Static `llvm-objdump` scans were performed on every variant: largest observed stack frame remained `1824 B` (`<track_throne>`) across baseline, `cortex-a720`, `cortex-x4`, and `thinlto-fixed` (vs 16 KiB `VMAP_STACK`).
2. **`CONFIG_KASAN_HW_TAGS=y` + ROM cmdline `kasan=off`:** Hardware MTE is disabled at runtime by the ROM command line (`kasan=off` recorded in `docs/BOOT-NOTES.md`). `CONFIG_KASAN_HW_TAGS=y` remains compiled in to preserve GKI/KMI compatibility.
3. **`CONFIG_CRYPTO_MANAGER_DISABLE_TESTS=y`:** In-kernel boot-time crypto self-tests are disabled in the GKI config. As a result, crypto algorithm self-tests for the newly enabled `SHA1_ARM64_CE`, `SHA3_ARM64`, `AES_ARM64_CE_CCM`, and `NHPOLY1305_NEON` drivers were **not executed** on the build host and must be tested via a dedicated test build (with `CONFIG_CRYPTO_MANAGER_DISABLE_TESTS=n`) or on-device `kcapi`/`tcrypt` validation (see `BENCHMARK-PLAN.md`).
4. **ROM userspace sysctls (out of kernel scope):** Per `docs/BOOT-NOTES.md`, some ROMs ship `perf_event_paranoid=-1`, `fs.protected_symlinks=0`, `fs.protected_hardlinks=0`, and `unprivileged_bpf_disabled=0`. These remain untouched in the kernel tree.
5. **ThinLTO note:** Early test build accidentally overrode `KBUILD_LDFLAGS` on the CLI, dropping `-mllvm -import-instr-limit=5` (inflating `.text` +14.3% and OOM-killing `pahole` at 7.0 GiB RSS). Fixed via linker wrapper preserving all `KBUILD_LDFLAGS`.
