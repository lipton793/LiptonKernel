# LiptonKernel 6.1.195 Keemun — On-Device Benchmark & Verification Plan (`BENCHMARK-PLAN.md`)

> [!IMPORTANT]
> No physical POCO F6 (`peridot`) was connected to the build environment. All measurements below are **pending on-device execution**. Do not promote `Opt-RC` or `Opt-ThinLTO-A720-Exp` to `stable` until this plan passes on real hardware.

## 1. A/B Test Matrix

Flash only `boot` via AnyKernel3 (`do.modules=0`; never touch `vendor_dlkm`/`system_dlkm`/`init_boot`/`vbmeta`):

1. **A — Baseline:** `LiptonKernel-6.1.195-Keemun-v1.1-Baseline.zip`
2. **B — Opt-RC:** `LiptonKernel-6.1.195-Keemun-Opt-RC.zip` (`LTO_NONE` + `-mtune=cortex-a720` + 7 commits)
3. **C — Opt-ThinLTO-A720-Exp:** `LiptonKernel-6.1.195-Keemun-Opt-ThinLTO-A720-Exp.zip` (experimental; run 30-min soak test watching `/sys/fs/pstore/`)

Keep identical conditions: same ROM, brightness, ambient temp (22–24 °C), Airplane mode or fixed Wi-Fi AP, battery ≥ 70%, 5-min cooldown between runs, `LiptonManager` **not installed** (baseline kernel-only validation).

## 2. Boot & Functional Checklist

- Verify `uname -r`, `dmesg | grep -iE 'disagrees about version|unknown symbol|Call trace|BUG:|WARNING:|panic'`.
- Confirm loaded module count matches stock Baseline (`~445–501` depending on ROM).
- Test: Display (60/90/120 Hz + AOD + HBM), UDFPS, touchscreen, GPU, Wi-Fi, Bluetooth, mobile data/VoLTE/IMS, audio (speaker, BT, USB, Lipton4FX), camera, charging, USB Gadget, Lipton Rescue Mode, deep sleep.
- Check SELinux remains `Enforcing` (`getenforce`).

## 3. Crypto Verification (Newly Enabled ARM64 CE/NEON Drivers)

```sh
# Confirm accelerated drivers registered with higher priority:
adb shell "su -c 'cat /proc/crypto | grep -A 6 -E \"name.*: (sha1|sha3-256|sha3-512|ccm\(aes\)|nhpoly1305)\"'"
# Optional: boot a test config with CONFIG_CRYPTO_MANAGER_DISABLE_TESTS=n
# and inspect: dmesg | grep -iE 'alg:|self-test|passed|failed'
```

## 4. Reproducible Performance & Latency Commands

### A. Scheduler Wake-Up Latency & Interactive Jitter
```sh
adb shell "su -c 'cyclictest -m -Sp90 -i200 -l100000 -q'"
adb shell "su -c 'stress-ng --cpu 8 --timeout 60s --metrics-brief'"
# ftrace wakeup latency (sched_wakeup -> sched_switch delta):
adb shell "su -c 'echo wakeup > /sys/kernel/tracing/current_tracer; sleep 10; cat /sys/kernel/tracing/latency_trace'"
```

### B. App Launch, Frame Pacing & Memory Pressure (P95/P99)
- Cold start 10× each for Settings, Chrome, Camera, Files via `am start -W <component>`.
- Record frame timings via `dumpsys gfxinfo <pkg> framestats` during 60 s scrolling.
- Capture Perfetto trace (120 Hz + `sched`, `gfx`, `freq`, `idle`, `am`, `binder_driver`).
- Run `stress-ng --vm 2 --vm-bytes 2G --timeout 60s` while switching foreground apps; check `dmesg` for `lmkd` vs kernel OOM (`out_of_memory`).

### C. Network GRO / TCP Throughput & Latency
```sh
iperf3 -c <LAN_HOST> -t 30 -P 4
iperf3 -c <LAN_HOST> -t 30 -R -P 4
# Compare SoftIRQ CPU share in /proc/softirqs before/after
```

### D. Suspend/Resume & Idle Power Drain
```sh
# Enable pm_print_times / suspend_stats to measure workqueue freeze/thaw speedup:
adb shell "su -c 'cat /sys/power/suspend_stats/last_hw_sleep; cat /sys/power/suspend_stats/total_time'"
# Measure screen-off drain over 2 hours (Wi-Fi on, Doze active) and check /sys/kernel/debug/wakeup_sources
```

### E. Storage (F2FS / UFS 4.0)
```sh
fio --name=randrw --filename=/data/local/tmp/fio.bin --size=512M --bs=4k --rw=randrw --ioengine=libaio --iodepth=32 --runtime=30 --group_reporting
```

### F. ThinLTO 30-Minute Soak Test (Required Before Any ThinLTO Promotion)
- Simultaneous game/GPU load, camera preview, audio playback, and app switching for 30 min.
- Check `/sys/fs/pstore/` and `dmesg` for zero stack-overflow panics, `kcfi` faults, or `UBSAN_TRAP` crashes.

## 5. AutoFDO Profile Collection Workflow (Future Iteration)

If on-device profiling is performed later:
```sh
# 1. Capture branch/instruction samples on POCO F6 using simpleperf:
adb shell "su -c 'simpleperf record -a -e cycles:k --duration 300 -o /data/local/tmp/perf.data'"
# 2. Convert with AutoFDO create_llvm_prof (install on build host) -> kernel.afdo
# 3. Rebuild with CONFIG_AUTOFDO_CLANG=y and CLANG_AUTOFDO_PROFILE=kernel.afdo
```
