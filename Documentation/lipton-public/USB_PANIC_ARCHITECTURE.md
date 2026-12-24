# LiptonKernel 6.1.195 Keemun v1.1 — Lipton USB Gadget & Lipton Panic Engine

## 1. Архитектура

### 1.1 Lipton USB Gadget
```text
LiptonManager (UsbGadgetScreen.kt)
  └── KernelRepository.kt (только фиксированные аргументы + key=value через stdin)
        └── liblipton_helper.so imagedrive (native/imagedrive.c, ARM64 PIE, root)
              ├── flock(/data/adb/lipton/imagedrive.lock) — сериализация FSM
              ├── Конечный автомат: IDLE -> PREPARING -> ACQUIRING_UDC -> CONFIGURING
              │                     -> ACTIVE -> FLUSHING -> RELEASING_UDC -> RESTORING -> IDLE
              │                     (ошибки -> ERROR с rollback / recovery_required)
              ├── Защищённое хранилище: /data/lipton_images/{isos,disks,backups} (0700 root:root)
              ├── SELinux Enforcing модуль: lipton_usb_sepolicy (тип lipton_img_file)
              ├── Координация Android USB HAL: ctl.stop/start vendor.usbgadget-hal
              ├── Профили: modern (USB 3.0, stall=1) | legacy_bios (USB 2.0, stall=0, fixed HDD)
              └── Kernel telemetry: /sys/kernel/lipton/imagedrive/{io_read_bytes,io_write_bytes,io_errors,usb_reset_count}
```

### 1.2 Минимальная политика SELinux (`lipton_usb_sepolicy`)
```sepolicy
type lipton_img_file file_type
allow kernel system_data_root_file dir { search getattr }
allow kernel lipton_img_file dir { search read getattr }
allow kernel lipton_img_file file { read write open getattr }
```
- Глобальный `Permissive` НЕ используется.
- Доступ ядра к `app_data_file` НЕ расширяется.
- Перед открытием backing-файла в режиме `Enforcing` помощник проверяет реальный `security.selinux` xattr и перечитывает `lun.N/ro`, чтобы отменить активацию при тихом понижении до read-only (`storage_common.c:194`).

### 1.3 Lipton Panic Engine
```text
LiptonManager (PanicEngineScreen.kt, NfcPanicActivity.kt, LiptonDeviceAdminReceiver.kt)
  ├── Owner Auth: KeyguardManager.createConfirmDeviceCredentialIntent (без сторонних зависимостей)
  ├── liblipton_helper.so panic (native/panic_engine.c)
  │     ├── Trigger Manager: evdev O_RDONLY БЕЗ EVIOCGRAB (Button/Combo), NFC NDEF HMAC-SHA256, Manual, App-local PIN
  │     ├── Authentication Manager: CSPRNG 32B secret (/dev/urandom), RFC 2104 HMAC-SHA256, constant-time compare
  │     ├── Policy Engine: Level 1 (Lock), Level 2 (Protect), Level 3 (Secure USB), Level 4 (Secure Reboot)
  │     ├── Action Executor: фиксированный enum (без shell и произвольных команд), flock + идемпотентность
  │     └── Audit Manager: /data/adb/lipton/panic/audit.log (0600, max 500 строк, без секретов/PIN/биометрии)
  └── Kernel Integration: drivers/lipton/lipton_panic.c (/sys/kernel/lipton/panic/, CAP_PANIC = BIT(6))
```

## 2. Программные API (`liblipton_helper.so`)

### `imagedrive <cmd>` (данные передаются через stdin в формате `key=value\n`)
- `status`, `list`, `diag`, `storage-stats`
- `policy-check`, `policy-install`
- `migrate`, `import`, `export`, `image-verify`
- `mode-start` (`mode=iso|disk|dual|portable|multiboot|rescue`, `profile=modern|legacy_bios`, `iso_name=...`, `disk_name=...`, `cdrom=0|1`)
- `disk-create` (`name=...`, `size_gb=...` | `size_mb=...`, `sparse=0|1`, `reserve_gb=...`)
- `disk-resize` (только увеличение!), `disk-rename`, `disk-backup` (sparse-aware `SEEK_DATA`/`SEEK_HOLE`), `disk-delete`
- `start`, `disk-start`, `install-start` (обратная совместимость)
- `stop`, `restore`

### `panic <cmd>`
- `status`, `config-set`, `trigger` (`source=manual|nfc|button|combo|app_pin`, `level=1..4`, `test=0|1`)
- `restore`, `daemon`, `stop-daemon`
- `nfc-enroll`, `nfc-list` (не выводит `key_hex`), `nfc-revoke`, `nfc-delete`, `nfc-verify`
- `audit`, `audit-clear`

### Sysfs-узлы ядра (`protocol_version = 1`, `capabilities` + `CAP_PANIC = 0x40`)
- `/sys/kernel/lipton/imagedrive/{imagedrive_available,imagedrive_implementation,io_read_bytes,io_write_bytes,io_errors,usb_reset_count,stats_reset}`
- `/sys/kernel/lipton/panic/{available,state,armed,last_level,last_ts_ms,trigger_count,event}` (`event`: строго `0..4`)
