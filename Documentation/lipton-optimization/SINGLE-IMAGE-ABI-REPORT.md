> **Примечание (обновлено):** Требование единого бинарного `Image` заменено архитектурой **Universal MultiABI** (один публичный `LiptonKernel-6.1.195-Keemun.zip` с автовыбором совместимого образа и дедупликацией `cpio + xz -9`). Актуальный отчёт: [`MULTIABI-ARCHITECTURE.md`](MULTIABI-ARCHITECTURE.md).

# LiptonKernel 6.1.195 Keemun — Single-Image Universal ZIP & ABI Blocker Report

## 1. Единый установочный артефакт

- **Файл:** `LiptonKernel-6.1.195-Keemun.zip`
- **ZIP SHA-256:** `45ff7356bbbe894e1d4527d97ffe0e8255c64ad807a2e0345971ac626364046b`
- **Единственный встроенный `Image` SHA-256:** `47da24f0f183e1a2c4233dfea2ac475b9ba7ff63bf42c3d329c7b60156e5fb52` (`36,907,520` байт)
- **`tools/vmlinux.symvers` SHA-256:** `ce3c64e372d1c5c2035cbfd8df89175a11dc3c5fec586265299977c007bff15b` (`15,808` символов)
- **Ветка / конфигурация:** `lipton/6.1.195-keemun-optimization`, единый `lipton_peridot_universal_defconfig` (`LTO_NONE` + `CONFIG_ARM64_TUNE_CORTEX_A720=y` + 7 оптимизационных коммитов + 4 ARM64 CE/NEON ускорителя)
- **MultiABI / отдельные редакции / `profiles/`:** **полностью удалены**; в архиве ровно **один** образ `Image`.
- **Установщик AnyKernel3:** использует `lipton_detect_slot()` (`getprop`/`/proc/bootconfig`/`/proc/cmdline`/`resetprop`/`bootctl`), строгий fail-closed `lipton_kabi_check` (без обхода CRC/KMI/ABI/MODVERSIONS) и пишет только в `boot$slot`.

## 2. Матрица проверки одного и того же `Image` (`47da24f0...5fb52`)

| Прошивка | Источник образца | Модули | Bad | CRC Δ | Unresolved | Вердикт |
|---|---|---:|---:|---:|---:|---|
| PixelOS Latest | `compat-r2/pixelos` | 460 | 0 | 0 | 0 | **`COMPATIBLE`** |
| LineageOS Latest (24) | `samples/los24` | 460 | 0 | 0 | 0 | **`COMPATIBLE`** |
| crDroid 13.1 | `compat-r2/crdroid` | 461 | 0 | 0 | 0 | **`COMPATIBLE`** |
| Lunaris AOSP 3.14 Official | `compat-r2/lunaris-official` | 460 | 0 | 0 | 0 | **`COMPATIBLE`** |
| PenguinOS 17.1 Celerity CLO | `compat-r2/penguin` | 447 | 0 | 0 | 0 | **`COMPATIBLE`** |
| Peridot CLO reference | `samples/peridot-clo` | 460 | 0 | 0 | 0 | **`COMPATIBLE`** |
| HyperOS 3 Global | `compat-r2/hyperos3` | 494 | 0 | 0 | 0 | **`COMPATIBLE`** |
| HyperOS 4 China | `compat-r2/hyperos4-cn` | 501 | 0 | 0 | 0 | **`COMPATIBLE`** |
| HyperOS 4 CN Refined (v1) | `compat-r2/refined` | 501 | 0 | 0 | 0 | **`COMPATIBLE`** |
| HyperOS 4 CN Refined V2 (`20261220`) | `pixeldrain:k8xWhsXy` (`vendor_boot.img` only) | 345 | 2* | **0** | 9* | **ABI совпадает (`0` CRC Δ)** (*`libarc4`/`rfkill` лежат в `system_dlkm` внутри `super.img`*) |
| **Infinity X 4.3** | Лог устройства (скриншоты) + `infinity-public` symvers | — | — | **2,652** | 0 | **BLOCKED (чужой несовместимый ABI)** |
| **The Clover Project 4.2** | `compat-r2/clover` | 463 | 357 | **2,467** (`2,593` vmlinux) | 0 | **BLOCKED (чужой несовместимый ABI)** |
| **The Clover Project 4.3** | `ota.thecloverproject.com/...20261220...` | 463 | 357 | **2,467** (`2,593` vmlinux) | 0 | **BLOCKED (чужой несовместимый ABI)** |
| **Axion OS 2.7** *(для 2.9 образ не предоставлен)* | `compat-r2/axion27` | 459 | 350 | **2,389** | 1 (`cpu_boost_kick`) | **BLOCKED (4-й ABI; образец 2.9 отсутствует)** |
| **Lunaris Community** *(справочно)* | `compat-r2/lunaris-community` | 462 | 439 | **11,521** | 6 | **BLOCKED (сторонний несовместимый ABI)** |
| **Penguin OS 17.1.1** | `gofile.io/d/eYdFb7Dq` | — | — | — | — | **PENDING (Gofile возвращает HTTP 401 без браузерного токена)** |

## 3. Техническое доказательство блокировки (почему единый `Image` физически не может покрыть Infinity X / Clover / Axion)

При строгом `CONFIG_MODVERSIONS=y` (без подделки CRC, обхода ABI и замены `vendor_dlkm`) каждый экспортируемый символ в таблице CRC `vmlinux` имеет **ровно одно** 32-битное значение CRC. Пресобранные `.ko`-модули этих ROM требуют **взаимоисключающие** CRC для одних и тех же символов:

| Символ | GKI / `Universal` (9 ROM) | Infinity X 4.3 | Clover 4.2 / 4.3 | Axion 2.7 |
|---|---|---|---|---|
| `wake_up_process` | **`0x73e2bcf1`** | **`0x72dea583`** | **`0x9ea3dedb`** | *(отдельный CRC)* |
| `device_create` | `0x6bc6324b` | `0x44480784` | `0x44480784` | *(отдельный CRC)* |
| `device_destroy` | `0xc2569e41` | `0x665203b2` | `0x665203b2` | *(отдельный CRC)* |
| `_dev_info` | `0xef3cb484` | `0x5ac33413` | `0x5ac33413` | `0x8defdbc2` |
| `_dev_err` | `0xf27ed00b` | `0x0ddbfd3e` | `0x0ddbfd3e` | `0xe0603972` |
| `init_net` | `0xe139b2bb` | `0xcc1a225c` | `0xcc1a225c` | *(отдельный CRC)* |

### Корневая причина расхождения

1. **Infinity X 4.3** и **The Clover Project 4.2/4.3** пересобраны с изменённым ABI ядра относительно ACK/GKI 6.1.195:
   - Не-GKI стек **TCP BBRv3 / PLB** (`+3` экспорта: `tcp_plb_check_rehash`, `tcp_plb_update_state`, `tcp_plb_update_state_upon_rto`), меняющий раскладку `struct tcp_sock`, `struct inet_connection_sock`, `struct tcp_congestion_ops` и `struct netns_ipv4`.
   - Между собой **Infinity X** и **Clover** также несовместимы (**`899` CRC mismatch**): в Infinity удалено поле `struct sched_group_capacity.next_update` (`wake_up_process=0x72dea583`), тогда как в Clover оно присутствует и убран `tcp_congestion_ops.min_tso_segs` (`wake_up_process=0x9ea3dedb`), плюс `compat-r2/clover/btf.diff` фиксирует расхождение размеров `f2fs_sb_info` (`4440` vs `4512`), `f_hidg` (`1408` vs `1280`), `f_uvc_opts` (`488` vs `512`), `its_node` (`400` vs `464`), `net_bridge` (`1720` vs `1712`).
2. **Axion 2.7** имеет 4-й набор CRC и отсутствующий в GKI символ `cpu_boost_kick` (импортируется `msm_drm.ko`).
3. Даже при незаконном отключении `CONFIG_MODVERSIONS` загрузка сторонних `.ko` на ядро с другой раскладкой C-структур приводит к обращению по неверным смещениям, kernel panic и повреждению памяти.

## 4. Что требуется для поддержки заблокированных ROM единым `Image`

Без разделения на редакции и без обхода проверок единственный корректный путь:
- **На стороне ROM:** сборка vendor-модулей (`vendor_boot`/`vendor_dlkm`/`system_dlkm`) против стандартного GKI 6.1 ABI (как уже делают PixelOS, LineageOS, crDroid, Lunaris Official, PenguinOS CLO, HyperOS 3/4 и Refined).
- **Альтернатива вне запрета:** замена `vendor_dlkm`/`system_dlkm` не допускается без технической необходимости, и в рамках Image-only установщика единого `LiptonKernel-6.1.195-Keemun.zip` эти 3 не-GKI семейства корректно отклоняются гейтом без модификации разделов.
