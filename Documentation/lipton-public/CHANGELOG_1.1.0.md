# Changelog — LiptonKernel 6.1.195 Keemun v1.1 & LiptonManager 1.1.0

## Lipton USB Gadget
- **SELinux Enforcing**: выделено изолированное хранилище `/data/lipton_images/{isos,disks,backups}` и минимальная KSU-политика `lipton_usb_sepolicy` (`type lipton_img_file file_type`, строго минимальные права `{ read write open getattr }` для `kernel`). Добавлена безопасная атомарная миграция старых образов из `no_backup/` и проверка защиты от тихого понижения до read-only (`selinux_ro_fallback`).
- **Координация UDC и USB HAL**: реализован синхронизированный конечный автомат состояний (`IDLE -> PREPARING -> ACQUIRING_UDC -> CONFIGURING -> ACTIVE -> FLUSHING -> RELEASING_UDC -> RESTORING -> IDLE` / `ERROR`) с `flock`, сохранением/восстановлением `sys.usb.config` и `vendor.usb.config` и штатной остановкой/запуском `vendor.usbgadget-hal`.
- **Legacy BIOS (Phoenix Award)**: добавлен профиль `legacy_bios` (`bcdUSB=0x0200`, `high-speed`, `stall=0`, стандартный `inquiry_string`, `removable=0` в однодисковом режиме `Portable OS`) и предупреждение о дисках `> 32 ГБ`.
- **6 режимов**: `ISO`, `Virtual Disk`, `Dual LUN`, `Portable OS`, `MultiBoot`, `Rescue`.
- **Управление дисками**: именованная библиотека, sparse и preallocated (`fallocate`), резерв свободного места Android, увеличение размера (grow-only), переименование, удаление, sparse-aware резервное копирование, импорт/экспорт SAF, проверка SHA-256 + MBR/GPT/ISO9660.
- **Мониторинг UFS и USB**: реальные аппаратные дескрипторы UFS (`Pre-EOL`, `Life Time Estimation A/B`, `wb_life_time_est`, ошибки `PA/DL/DME/Abort`, температура `flash_therm`), разделённые со статистикой Lipton USB Gadget (`io_read_bytes`, `io_write_bytes`, `io_errors`, `usb_reset_count`, длительность сессии). Вымышленные TBW/% износа не выводятся.

## Lipton Panic Engine
- Добавлен минимальный координационный узел ядра `drivers/lipton/lipton_panic.c` (`/sys/kernel/lipton/panic/`, строго фиксированный enum `0..4`, `CAP_PANIC = BIT(6)`, совместимо с `protocol_version = 1`).
- Реализована модульная userspace-подсистема (`native/panic_engine.c`, `sha256.c`): Button Panic (evdev `O_RDONLY`, без `EVIOCGRAB`), Combo Panic (`VOL_UP+VOL_DOWN`), NFC Panic (NDEF URI `lipton://panic/v1`, привязка UID + HMAC-SHA256 + отзыв + защита счётчика), Manual Panic и локальный Panic PIN (PBKDF2-HMAC-SHA256).
- 4 обратимых профиля: Level 1 (Lock), Level 2 (Protect), Level 3 (Secure USB), Level 4 (Secure Reboot). Никаких деструктивных вайпов и автоматического Factory Reset.
- Валидация конфликтов с Android Emergency SOS (`5× Power`), Recovery (`VolUp+Power`), Fastboot/Screenshot (`VolDown+Power`) и принудительной перезагрузкой (`VolUp+VolDown+Power`).
- Честное отображение ограничений ROM/HAL: системный Keyguard PIN Panic и Fingerprint Panic (ID отдельного пальца) явно помечены как недоступные без патча Android Framework / поддержки vendor HAL.
- Локальный журнал событий `audit.log` (`0600`, ring-buffer 500 записей, без секретов/PIN/биометрии).
