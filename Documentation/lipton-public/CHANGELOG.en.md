# LiptonKernel 6.1.195 Public Edition — changelog (EN)

## Added

- **Dedicated public branch** `lipton/6.1.195-public`, based on the Universal stock-display branch; experimental branches were left untouched.
- **Central policy coordinator** `/sys/kernel/lipton/` (protocol v1): one kthread ticking at 200 ms only while features are enabled, event-driven PSI triggers, cgroup v2 resolution, fixed subsystem priority, readback, reason/error codes, synchronous apply and `/sys/kernel/lipton/reset`.
- **Lipton FrameGuard:** temporary `cpu.uclamp.min` request for `top-app`/`foreground` driven by CPU PSI `some`; target 10–60% (default 30%), hold 200–2000 ms (default 600 ms), respects Power HAL/platform values, yields to Sustain.
- **Lipton App Continuity:** pressure-aware `memory.low` protection for `top-app`/`foreground`, bounded budget 16–1024 MB (default 256 MB, additionally capped at RAM/8), halved under `mem some`, released under `mem full`, `WORKINGSET_REFAULT_FILE` telemetry and ownership-safe restore.
- **Lipton Predictive Launch:** versioned kernel budget/heartbeat interface plus a root agent shipped in the APK. The agent observes foreground transitions via `top-app/cgroup.procs`, stores only code-artifact paths/identities/extents under `/data/app`, expires stale profiles, revalidates `stat/fstat`, respects the kernel budget and stops under memory/I/O pressure or Sustain. Profiles can be deleted from the app.
- **Lipton Sustain Engine:** thresholds derived from each CPU/GPU thermal zone's own passive/hot/critical trips (no universal temperature table), sustained enter/exit timers, 3 °C release hysteresis, two-stage frequency caps (warm 80%, hot 60%) via standard `freq_qos` maximum-frequency requests. Vendor thermal cooling and Power HAL keep priority; OPPs, voltages and trips are untouched.
- **Lipton Storage Shield:** resolves the whole backing block device of `/data`, tightens only `background` cgroup write bandwidth through native `blk-throttle`/`io.max` (default 48 MB/s, hold 1000 ms) on interactive load and IO PSI; reads and sync semantics are not blocked, previous limit is restored.
- **Lipton USB ImageDrive:** kernel capability plus a restricted root helper using the ConfigFS USB Mass Storage Gadget. Read-only, validated regular ISO/IMG files only, never physical block devices or Android partitions; saves/restores original UDC binding, supports `start/stop/restore/status`, keeps transaction state root-only and recovers stale state after boot.
- **LiptonManager 1.0.0-public:** rewritten in Kotlin/Compose Material 3 with Dynamic Color, light/dark themes, normal and advanced modes, user-facing names/descriptions, state cards, advanced parameters with ranges/units/consequences/recommended values, a SAF-based ImageDrive screen and a Predictive Launch screen.
- **Safe migration** from LiptonManager 0.3.2-expressive: stops the legacy rescue daemon, removes its script/flags, clears forced display refresh overrides, disables available OC unlock knobs, restores the legacy CPU/GPU baseline clamped to stock bounds and cleans only legacy app-owned preference keys.

## Changed

- `drivers/Kconfig`, `drivers/Makefile`, defconfig: wired in the built-in `drivers/lipton` suite and `CONFIG_LIPTON_*` options.
- `kernel/sched/core.c`, `mm/memcontrol.c`, `block/blk-throttle.c`, `drivers/thermal/thermal_helpers.c`: added non-exported built-in helpers for `uclamp`, `memory.low`, `io.max` and thermal-zone snapshot.
- AnyKernel3 packaging updated with the Public Edition image, fresh `vmlinux.symvers`, `lipton.disp_oc` cmdline cleanup and no OC options.

## Removed / excluded from the public edition

- `drivers/of/lipton_disp_oc.c`, `CONFIG_LIPTON_DISP_OC` and the live-DT display OC engine (144 Hz etc.).
- Display/CPU/GPU OC controls from LiptonManager, legacy sliders, OC presets (`unlock`, `extreme`), related shell commands, the 90 Hz rescue background daemon, saved refresh-rate targets and OC flags.
- New subsystems contain no thermal bypasses, voltage/OPP/trip modifications, arbitrary block-device access or arbitrary command execution.

## Verification

- Built `Image` for `6.1.195-android14-11-LiptonKernel-Keemun`; `Module.symvers` and `vmlinux.symvers` are identical to the original Universal Keemun; `btfdiff.py` reports 0 changed common structs; KABI checks pass on saved LineageOS 24 (460), HyperOS 4 CN (501) and peridot-clo (460) module sets with 0 CRC mismatches and 0 unresolved symbols.
- Built `liblipton_helper.so` (aarch64 PIE) and APK 1.0.0-public; syntax/smoke checks for scripts and integrity checks for ZIP/APK passed.

## Not tested and known limitations

- **The kernel was not flashed to or booted on a POCO F6.** Runtime subsystem tests, on-device vendor module loading and regressions for UDFPS/Goodix/Focaltech/Wi-Fi/Bluetooth/cellular/audio/USB/suspend/ZRAM/F2FS/UFS/Rescue Mode were not run.
- **No measurements were performed** for p95/p99 frame time, jank, energy, temperature, launch time, RAM, I/O or OOM. No performance or battery-life improvements are claimed.
- Predictive Launch requires readable `/proc/<pid>/maps` and cgroup v2 `top-app` from the root domain and degrades safely to `limited` otherwise. It learns mapped code-artifact extents and foreground transitions rather than tracing every `read()`.
- USB ImageDrive supports only locally reachable ISO/IMG files (not cloud SAF providers), is read-only and does not emulate a CD-ROM; MTP may be unavailable meanwhile; PC enumeration and MTP restoration were not tested.
- The APK is signed with the build environment debug key and has not been UI-tested on a device.
- `KernelSU`/`drivers/kernelsu` remain untracked symlinks to the existing KernelSU-Next checkout, as in the original tree.
