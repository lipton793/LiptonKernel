# LiptonKernel 6.1.195 Public Edition — отчёт о сборке и проверках

Дата сборки: 20.12.2026 (MSK).  
Сервер сборки: `2.27.60.228`, Ubuntu 24.04.5, Neutron clang 23.0.0git, `ld.lld`, GNU make, NDK 28.2.13676358, JDK/Gradle 8.11.1, AGP 8.9.2, Kotlin 2.1.21.

## 1. Выполненные проверки

| Проверка | Результат |
|---|---|
| Конфигурация ядра `lipton_peridot_universal_defconfig` + `olddefconfig` | Успешно; `CONFIG_LIPTON_PUBLIC=y`, все шесть `CONFIG_LIPTON_*` включены, `CONFIG_LIPTON_DISP_OC` не установлен. |
| Сборка `Image` (`bash build.sh Image`) | Успешно, `EXIT=0`; `Linux version 6.1.195-android14-11-LiptonKernel-Keemun ... #5 SMP PREEMPT`. Предупреждений в новых/изменённых файлах нет (единственные предупреждения вне нашего кода: переопределения рецептов в `Makefile` и `extract-cert.c`/`sorttable.c`). |
| `out/Module.symvers` | Побайтно идентичен `/srv/peridot-kernel-port/lipton-6.1.195-universal/out/Module.symvers`. |
| `out/vmlinux.symvers` | Побайтно идентичен `/srv/peridot-kernel-port/lipton-6.1.195-universal/out/vmlinux.symvers`. |
| `btfdiff.py` (Universal baseline vs Public) | 0 различающихся общих записей STRUCT/ENUM/UNION. |
| `lipton_kabi_check` (из `lipton-6.1.195-infinity/lipton_kabi_check.c`, собран под host) с `out/vmlinux.symvers` и vermagic `SMP preempt mod_unload modversions aarch64` | LineageOS 24: `modules=460 bad=0 crc_mismatch=0 unresolved=0 bad_vermagic=0 RESULT=COMPATIBLE`; HyperOS 4 CN: `modules=501 bad=0 crc_mismatch=0 unresolved=0 bad_vermagic=0 RESULT=COMPATIBLE`; peridot-clo: `modules=460 bad=0 crc_mismatch=0 unresolved=0 bad_vermagic=0 RESULT=COMPATIBLE`. |
| Синтаксис `anykernel.sh` | `sh -n` → 0. Проверено отсутствие логики 144 Гц/OC; cmdline только очищает `lipton.disp_oc`. |
| Синтаксис/дымовой запуск скрипта чтения LiptonManager | `sh -n` → 0; на сервере без `/sys/kernel/lipton` корректно печатает `K_IFACE=0`; функция определения устройства `/data` проверена подстановкой корневой точки монтирования. |
| Сборка `liblipton_helper.so` ARM64 (`aarch64-linux-android26-clang`, `-Wall -Wextra -Werror`) | Успешно; ELF PIE aarch64, interpreter `/system/bin/linker64`, 35 576 байт. |
| Хост-компиляция помощника (`gcc -Wall -Wextra -Wno-format-truncation`) и `imagedrive status` | Успешно; на сервере без configfs: `available=0`, `state=unavailable`, `hardware_error=-19`. |
| Сборка APK (`gradle --offline --no-daemon assembleDebug assembleRelease`) | Успешно; release APK 15 МБ, подписан debug-ключом, `versionCode=6`, `versionName=1.0.0-public`, `extractNativeLibs=true`, `debuggable` отсутствует. |
| Содержимое APK | `lib/arm64-v8a/liblipton_helper.so` присутствует, SHA-256 совпадает с собранным помощником (`1021e0ac…a61`). |
| Подпись APK (`apksigner verify --print-certs`) | `Verifies`, APK Signature Scheme v2, сертификат `CN=Android Debug` (debug-ключ среды сборки). |
| Проверка результата упаковки ядра | `Image` внутри ZIP SHA-256 `9bfeaccb…a0e7` совпадает с `out/arch/arm64/boot/Image`. |

### Контрольные суммы артефактов

- `dist/LiptonKernel-6.1.195-Public.zip` — `8ff940ec8667a7f1b396184d5885186696802951dfe9cbd2ed65ff69f2adaff5`
- `dist/LiptonManager-1.0.0-public.apk` — `b3ff15f3c7abf315cc93d547403f386118bcbef604d0ac689260d6c9280e8ef3`
- `out/arch/arm64/boot/Image` — `9bfeaccb64e05a78616002eb0333cb0bcb5672210a55b7e567b5e44525f3a0e7`
- `native/liblipton_helper.so` — `1021e0ac1ea2a6c4e271a04ca102fd2dc9d254b2731b27e298930a77fdf99a61`
- `out/vmlinux.symvers` — `ce3c64e372d1c5c2035cbfd8df89175a11dc3c5fec586265299977c007bff15b`
- `out/Module.symvers` — `6fe44b5fd19ea317741f018f751bf2725edd541054c8ddb3d13a55dcd52c3490`

## 2. Что НЕ проверялось (важно)

У исполнителя нет физического POCO F6 / `peridot` и подключённого Android-устройства. Поэтому **не выполнялись**:

- прошивка `boot` и загрузка публичного `Image` на устройстве;
- проверка KMI на реальном запуске, загрузка vendor-модулей, suspend/resume, UDFPS, Goodix, Focaltech, Wi-Fi, Bluetooth, сотовая связь, аудио, USB, ZRAM, F2FS, UFS, Lipton Rescue Mode;
- запуск LiptonManager на Android, проверка Compose UI, SAF-выбора файла, root-миграции и работы `su`/KernelSU на устройстве;
- фактическое создание USB-gadget в ConfigFS, перечисление накопителя на ПК, возврат MTP/ADB после `stop`, поведение после выдёргивания кабеля и перезагрузки;
- работа демона Predictive Launch: чтение `/proc/<pid>/maps` из root-домена, доступность `/sys/fs/cgroup/top-app/cgroup.procs`, фактическая предзагрузка и её эффект;
- активация и readback подсистем на реальных cgroup/thermal/blk-throttle узлах прошивок;
- измерения p95/p99 времени кадра, jank, энергопотребления, температуры, времени запуска, RAM, I/O latency, OOM, refault. **Никаких утверждений о приросте производительности или энергоэффективности в отчёте нет.**

ABI-проверка с сохранёнными наборами модулей и совпадение символьных таблиц — необходимое, но недостаточное условие совместимости. Перед публикацией требуется прошивка и длительное тестирование на устройстве.

## 3. Соответствие ограничениям

- В публичной ветке отсутствует `lipton_disp_oc.c` и `CONFIG_LIPTON_DISP_OC`.
- В новых драйверах нет доступа к OPP/вольтажам/термопорогам; Sustain использует только `freq_qos` maximum-frequency запросы и штатные thermal trip как источник порогов.
- FrameGuard использует только `cpu.uclamp.min` через `task_group`; не используется `SCHED_FIFO/RR`.
- App Continuity использует только `memory.low` и не отключает LMKD/OOM.
- Storage Shield использует только штатный `blk-throttle` `io.max`-путь.
- USB ImageDrive не предоставляет блочные устройства и монтирует только обычный проверенный файл в режиме read-only.
- Predictive Launch хранит только метаданные файлов кода приложений и переходы; содержимое файлов и приватные данные не сохраняются.
- LiptonManager не предоставляет произвольную запись в kernel memory/sysfs и не исполняет пользовательский ввод как shell-команды.

## 4. Известные ограничения и риски

1. **Runtime не подтверждён.** Любая новая подсистема может вести себя иначе на конкретной ROM/ядре vendor. Состояния `unavailable/limited/error` предусмотрены для безопасной деградации, но требуют проверки на устройстве.
2. **FrameGuard:** зависит от cgroup v2 `top-app`/`foreground` и включённого PSI. Если прошивка использует другой layout cgroup или PowerHAL постоянно перезаписывает `cpu.uclamp.min`, функция вернёт `unavailable`/`limited`; эффективность не измерена.
3. **App Continuity:** `memory.low` — best-effort; фактическое удержание страниц зависит от MGLRU/reclaim и соседей по памяти. Возможны отличия в эффективности и расходе; LMKD и OOM не отключаются.
4. **Sustain Engine:** зависит от наличия подходящих thermal zone (`cpu*`, `cpuss*`, `gpu*`, `gpuss*`, `soc*`, `apc*`) и их trip-порогов; если драйвер не отдаёт температуры/трипы, подсистема недоступна. `freq_qos` влияет на максимум частоты, но итоговый эффект зависит от governor/PowerHAL. Нагрев и стабильность не измерялись.
5. **Storage Shield:** ограничивает только `background` blkcg на выбранном целом блочном устройстве; если `/data` находится на DM/MD без доступных slaves или blk-throttle не активен на очереди, будет `unavailable/error`. Асинхронный writeback может атрибутироваться другой cgroup. Возможны случаи, когда предел не достигает цели; измерения задержек не проводились.
6. **Predictive Launch:** это начальная реализация на основе карты загруженных файлов кода и переходов, а не покадрового/пофайлового трассирования чтений. Для обучения нужен доступ root-домена к `/proc/<pid>/maps` и `/sys/fs/cgroup/top-app/cgroup.procs`. На части прошивок SELinux может запретить чтение maps — тогда агент перейдёт в `limited`, профили не появятся. Демонизация и сохранение между перезагрузками на устройстве не проверялись; демон не стартует автоматически при загрузке.
7. **USB ImageDrive:** поддержаны только локальные файлы, доступные по пути (`primary:`/локальный том/`file://`); облачные и иные SAF-провайдеры отклоняются. Перед включением на ПК может быть недоступен MTP; автоматического ADB нет. При аварийном извлечении/сбое требуется `restore`. На устройстве не проверялось; при нехватке прав/узлов ConfigFS будет `unavailable`. Для реального ISO используется обычный read-only Mass Storage LUN (`cdrom=0`), а не оптический эмулятор.
8. **LiptonManager:** debug-ключ использован для подписи release-сборки; APK не проходил ручное/инструментальное тестирование на Android. Миграция старого приложения зависит от наличия старого файла `lipton_manager_baseline_v3`; если старая частота была разогнана сторонним модулем, baseline ограничивается `cpuinfo_min/max_freq` и потолком GPU 900 МГц для peridot. Сторонние OC-модули, изменяющие OPP/драйверы вне этих sysfs-узлов, миграция не удаляет — их нужно удалить отдельно и перезагрузиться.
9. **KernelSU-зависимость:** в рабочем дереве `KernelSU` и `drivers/kernelsu` — это untracked symlink на `/srv/peridot-kernel-port/lipton-6.1.194-universal/src/KernelSU` и `../KernelSU/kernel` соответственно (как в исходном экспериментальном дереве). Для чистой сборки нужно подготовить этот checkout отдельно; см. `BUILD.md`.

## 5. Карта тестов из задания (выполнено / не выполнено)

| Требование тестирования | Статус |
|---|---|
| Сборка ядра | Выполнено |
| Проверка KMI/ABI/Module.symvers/экспортов | Выполнено статически (см. выше) |
| BTF-дифф структур | Выполнено (0 изменений) |
| Сборка APK и помощника | Выполнено |
| Все функции выключены / по отдельности / вместе | Не выполнено на устройстве |
| Нагрузка CPU/память/накопитель, экран вкл/выкл, смена приложения, простой, thermal throttling | Не выполнено на устройстве |
| Сравнительное тестирование исходного и нового ядра, ROM-совместимость | Не выполнено на устройстве; проверен только ABI-контракт трёх сохранённых наборов модулей |
| Регрессии UDFPS/Goodix/Focaltech/Wi-Fi/Bluetooth/связь/аудио/USB/suspend/ZRAM/F2FS/UFS/Rescue Mode | Не выполнено на устройстве |
