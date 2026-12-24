# LiptonKernel 6.1.195 Keemun — Архитектура Universal MultiABI

## 1. Обзор

Единственный публичный установочный архив **`LiptonKernel-6.1.195-Keemun.zip`** реализует архитектуру **Universal MultiABI**:

- **Один публичный ZIP** для всех поддерживаемых прошивок POCO F6 (`peridot`, SM8635).
- **Единая версия ядра:** `6.1.195-android14-11-LiptonKernel-Keemun`.
- **Общее дерево исходников и общий набор оптимизаций (`Opt-RC`):** на каждом внутреннем семействе ABI применены все 7 проверенных оптимизационных коммитов (`LTO_NONE`, `-mtune=cortex-a720`, 4 ARM64 CE/NEON криптоускорителя, 5 патчей ядра для `mm/page_alloc`, `fs`, `workqueue`, `tcp/gro`, `cpuidle/teo`).
- **Минимально необходимые внутренние образы:** отдельные `Image` собираются **только** для математически несовместимых семейств CRC/ABI (`Universal`, `Infinity`, `Clover`).
- **Автоматический выбор без участия пользователя:** установщик `anykernel.sh` через `lipton_kabi_check` инспектирует фактические `.ko`-модули установленной прошивки (`vendor_boot`, `vendor_dlkm`, `system_dlkm`), проверяет замкнутый граф импортов/экспортов, `vermagic` и все CRC и требует **ровно одного** (`MATCH_COUNT == 1`) однозначного совпадения.
- **Fail-closed без обхода проверок:** `CONFIG_MODVERSIONS=y`, никаких подделок CRC, никаких замен штатных vendor-модулей, запись **только** в `boot$slot`. При `0` или `>1` совпадениях установка безопасно прерывается без модификации разделов.
- **Статус:** Release Candidate (`pending device test`) — не помечается `stable` до проверки загрузки и рантайм-тестов на реальном устройстве POCO F6.

## 2. Итоговый артефакт и дедупликация

| Параметр | Значение |
|---|---|
| Публичный ZIP | `LiptonKernel-6.1.195-Keemun.zip` |
| Размер ZIP | **`18,643,503` байт (`17.78 MiB`)** |
| ZIP SHA-256 | `4c1b8130e1db6292a680e0722a10e169d0bf21dcc16aad100c89e412caad506e` |
| Метод дедупликации | Солидный `cpio -o -H newc` (`Universal → Infinity → Clover`) + `xz -9 --check=crc32` (словарь `64 MiB`), сохранённый в ZIP без повторного сжатия (`zip -0`) |
| Размер `profiles.cpio.xz` | **`14,553,444` B (`13.88 MiB`)** против `110,723,072` B raw (**−86.9%**) и `46,243,236` B deflate-9 по раздельным `Image` (**−68.5%**) |
| SHA-256 `profiles.cpio.xz` | `dbf95a9f0dd261452fd1227bddfdc499d68bdd12c3ae278e88c42d06c2066eac` |
| Распаковка в recovery | Встроенный статический ARM64 `BusyBox v1.36.1-osm0sis` (`xzcat` + `cpio -i`), **`65 MiB` RAM**, ~`0.84` с; извлекается **только** совпавший `Image` с повторной проверкой SHA-256 |

*Примечание по дедупликации:* `xz -9` (64 MiB словарь) на 5 МБ компактнее эталонного `zstd -19 --long=27` (`19,606,751` B) и не требует сторонних бинарников. `xz -6` (8 MiB) и `xz -8` (32 MiB) не дотягиваются через границу одного `36.9 MiB` `Image` (`33.88` / `33.49` МБ). Проверка `--check=crc32` выбрана для гарантированной совместимости со встроенным `unxz` в BusyBox.

## 3. Внутренние семейства ABI

| Семейство | Ветка исходников | Символов | `Image` SHA-256 | `vmlinux.symvers` SHA-256 | Ключевое отличие от `Universal` |
|---|---|---:|---|---|---|
| `Universal` | `lipton/6.1.195-keemun-optimization` | 15,808 | `47da24f0f183e1a2c4233dfea2ac475b9ba7ff63bf42c3d329c7b60156e5fb52` | `ce3c64e372d1c5c2035cbfd8df89175a11dc3c5fec586265299977c007bff15b` | Базовый GKI 6.1.195 ABI (`wake_up_process=0x73e2bcf1`) |
| `Infinity` | `lipton/6.1.195-infinity-keemun-opt` | 15,811 | `20f6f25cc2b8bd2e8243931646fc213bc9bb31d99d713778bd340ea50e037b71` | `4c6822ac1d79349076db3f4cbfddbf6e45a7aeef17455a207f31da5ea48a17c9` | BBRv3/PLB (`+3` `tcp_plb_*`), без `sched_group_capacity.next_update` (`wake_up_process=0x72dea583`) |
| `Clover` | `lipton/6.1.195-clover-keemun-opt` | 15,811 | `85060ec1d1b87cc71ab9e66b3316047a8200a920456e552529c9f4003c2c27fa` | `befded181f5b5ddcb4f9c0dc5de650ce66268640f850ad2425b1690775a0e5ff` | BBRv3/PLB (`+3` `tcp_plb_*`), `next_update` сохранён, без `min_tso_segs`, `CONFIG_SCSI_UFS_HPB=y` (`wake_up_process=0x9ea3dedb`) |

Все три семейства подтверждённо имеют **0** изменений CRC относительно эталона `v1.1-MultiABI` (`added=0 removed=0 crc_changed=0`) и **4/4** слинкованных криптоускорителя (`sha1_ce_transform`, `sha3_ce_transform`, `aes_init`, `nhpoly1305_mod_init`). Взаимные расхождения ABI:

- `Universal` vs `Infinity`: **`2,652` CRC mismatch**, `only_Infinity=3`
- `Universal` vs `Clover`: **`2,593` CRC mismatch**, `only_Clover=3`
- `Infinity` vs `Clover`: **`899` CRC mismatch**, `only_Infinity=0`, `only_Clover=0`

## 4. Матрица совместимости ROM (реальная проверка `lipton_kabi_check_host`)

| Прошивка | Образец | Модулей | Автовыбор | CRC Δ | Unresolved | Статус |
|---|---|---:|---|---:|---:|---|
| PixelOS Latest | `compat-r2/pixelos` | 460 | `Universal` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| LineageOS Latest (24) | `samples/los24` | 460 | `Universal` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| crDroid 13.1 | `compat-r2/crdroid` | 461 | `Universal` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| Lunaris AOSP 3.14 Official | `compat-r2/lunaris-official` | 460 | `Universal` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| PenguinOS 17.1 Celerity CLO | `compat-r2/penguin` | 447 | `Universal` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| Peridot CLO reference | `samples/peridot-clo` | 460 | `Universal` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| HyperOS 3 Global | `compat-r2/hyperos3` | 494 | `Universal` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| HyperOS 4 China | `compat-r2/hyperos4-cn` | 501 | `Universal` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| HyperOS 4 CN Refined (v1) | `compat-r2/refined` | 501 | `Universal` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| HyperOS 4 CN Refined V2 (`20261220`) | `pixeldrain:k8xWhsXy` (`vendor_boot.img` only) | 345 | `Universal` (`0` CRC Δ) | **0** | 9* | **Частично подтверждено** (*`vendor_dlkm`/`system_dlkm` внутри `super.img` 6.3 ГБ*) |
| **Infinity X 4.3** | 3 скриншота recovery устройства | — | `Infinity` (`12/12` `module=` CRC) | **0** | 0 | **`COMPATIBLE` (по CRC устройства)** |
| **The Clover Project 4.2** | `compat-r2/clover` | 463 | `Clover` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| **The Clover Project 4.3** (`20261220`) | `ota.thecloverproject.com/...` | 463 | `Clover` (`1/3`) | 0 | 0 | **`COMPATIBLE`** |
| **Axion OS 2.7** *(для 2.9 образ отсутствует)* | `compat-r2/axion27` | 459 | отклонён (`0/3`) | 2,389 | 1 (`cpu_boost_kick`) | **BLOCKED (не-GKI `6.1.166-Beelzebul-2.1+`, 453 config-диффа, нет исходников)** |
| **Lunaris Community** *(справочно)* | `compat-r2/lunaris-community` | 462 | отклонён (`0/3`) | 11,521 | 6 | **BLOCKED (несовместимый не-GKI ABI)** |
| **Penguin OS 17.1.1** | `gofile.io/d/eYdFb7Dq` | — | — | — | — | **PENDING (Gofile возвращает HTTP 401 без JS-токена браузера)** |

## 5. Проверка `Infinity X 4.3` (12/12 `module=` CRC со скриншотов)

Все 12 значений `module=` со скриншотов OrangeFox на устройстве пользователя совпали с `profiles/Infinity/vmlinux.symvers`:
`wake_up_process=0x72dea583`, `device_create=0x44480784`, `device_destroy=0x665203b2`, `device_create_with_groups=0x6dd556fc`, `device_unregister=0xccec819b`, `_dev_info=0x5ac33413`, `_dev_err=0x0ddbfd3e`, `init_net=0xcc1a225c`, `dev_get_by_name=0xef44304f`, `netif_carrier_on=0xb765c9d5`, `netif_carrier_off=0x6b51d2e8`, `dev_get_stats=0x45bef111`.

*(В ранней сводке `netif_carrier_off` был перепутан местами с `provider=0x6508739f` от `Universal`; фактически `module=0x6b51d2e8` полностью совпадает с `Infinity`.)*

## 6. Что остаётся проверить на реальном устройстве POCO F6

1. Прошить `LiptonKernel-6.1.195-Keemun.zip` в recovery (OrangeFox / TWRP / Lineage Recovery) и убедиться в корректной распаковке `profiles.cpio.xz` через встроенный `BusyBox v1.36.1-osm0sis` (`xzcat` + `cpio -i`), автоматическом выборе ABI и загрузке Android.
2. Проверить дисплей (включая AOD/HBM/адаптивную герцовку), UDFPS, тачскрин, GPU, Wi-Fi, BT, звук, камеру, зарядку, глубокий сон и подсистемы Lipton.
3. При необходимости предоставить `Axion OS 2.9` (OTA или `vendor_boot`/`vendor_dlkm`/`system_dlkm`) и `Penguin OS 17.1.1` (прямой файл/ссылку без JS-токена Gofile) для проверки ABI.
