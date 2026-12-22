# Список изменений (RU) — LiptonKernel 6.1.195 Keemun Optimization Series

**Ветка:** `lipton/6.1.195-keemun-optimization` (базовый тег: `keemun-opt-baseline` @ `5290d64765e4`)  
**Статус:** Release Candidate / Experimental — **ожидает проверки на реальном POCO F6 (`peridot`)** (не помечено как `stable`).

## Внесённые изменения

- **Компилятор / ARM64 (`22a5f75e0d8e`):** Добавлена опция `CONFIG_ARM64_TUNE_CORTEX_A720` (`-mtune=cortex-a720` без изменения базового ISA ARMv8.x) и включена для SM8635. Также собрана и измерена матрица вариантов (`cortex-a720`, `cortex-x4`, `thinlto-fixed`, `thinlto-a720`).
- **Криптография (`0ce65278b1d7`):** Включены встроенные аппаратные ускорители ARM64 CE/NEON: `CONFIG_CRYPTO_SHA1_ARM64_CE`, `CONFIG_CRYPTO_SHA3_ARM64`, `CONFIG_CRYPTO_AES_ARM64_CE_CCM`, `CONFIG_CRYPTO_NHPOLY1305_NEON`.
- **Управление памятью (`26351bc23fee`):** Перенесён фикс `mm/page_alloc: don't increase highatomic reserve after pcp alloc` (upstream `20b3528682e9` через `android17-6.18-lts` `bf5a4bad990a`).
- **VFS / Порядок памяти ARM64 (`aad96a29846a`):** Перенесён фикс `fs: add missing fences to I_NEW handling` (`android17-6.18-lts` `a38c4b81125a`, Mateusz Guzik).
- **Workqueues / Сон и пробуждение (`78b8a2230da6`):** Перенесён патч `workqueue: Skip non-freezable workqueues in freeze and thaw` (`android17-6.18-lts` `36e73538a0db`, Samuel Wu).
- **Сетевой стек (`df3c21a26854`):** Перенесена микрооптимизация `tcp: gro: micro optimizations in tcp[4]_gro_complete()` (upstream `8f78010b701d8fdc290063f29fefc09aaaca4085`, Eric Dumazet).
- **Питание / Резервный CPUIdle (`54b442fbc4c5`):** Перенесён фикс `cpuidle: governors: teo: decay metrics below DECAY_SHIFT threshold` (upstream `b54df61c7428`, Rafael J. Wysocki). Примечание: на POCO F6 во время работы `qcom-cpu-lpm.ko` замещает `teo`.

## Сохранено без изменений

- Все подсистемы LiptonKernel, KernelSU-Next 3.4.2, BORE, MGLRU (`min_ttl_ms=0`), RCU Lazy (30 с), ADIOS, тюнинг UFS/F2FS, `HZ=250`, TCP BBRv1, kCFI, SCS, PAC, BTI, KASLR, KPTI, SELinux Enforcing, строгие проверки `MODVERSIONS`, термозащита и штатные OPP/напряжения.
- Без разгона CPU, GPU и дисплея.
