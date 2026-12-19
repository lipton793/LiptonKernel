# LiptonKernel Public Edition — версионируемый интерфейс (protocol v1)

Корень: `/sys/kernel/lipton/`. Все файлы принадлежат root; права: чтение `0400`, запись `0600`, команды сброса `0200`. LiptonManager обращается к ним через `su` (KernelSU-Next 3.4.2) фиксированными командами.

## Корневые атрибуты

| Файл | Доступ | Формат | Назначение |
|---|---|---|---|
| `protocol_version` | RO | `1` | Версия протокола. Приложение поддерживает только версию 1 и при другом значении блокирует операции. |
| `kernel_release` | RO | строка | Фактический `uname -r`. |
| `capabilities` | RO | `0x%x` | Битовая маска собранных функций. |
| `status` | RO | `key=value` | Сводное состояние PSI, подсистем и найденных cgroup. |
| `reset` | WO | `1` | Выключить все функции, вернуть рекомендованные настройки и снять все наши ограничения. |

Биты `capabilities`: 0 — FrameGuard, 1 — App Continuity, 2 — Predictive Launch, 3 — Sustain Engine, 4 — Storage Shield, 5 — USB ImageDrive.

`status` содержит:
- `protocol`, `capabilities`;
- `psi.available`, `psi.cpu`, `psi.mem`, `psi.mem_full`, `psi.io`, счётчики событий;
- для каждой подсистемы: `feature.<id>.enabled`, `.state`, `.reason`, `.error`;
- `cgroup.<top-app|foreground|background>.resolved|populated`.

## Состояния и причины

Состояния: `disabled`, `waiting`, `active`, `limited`, `unavailable`, `error`.

- `disabled` — функция выключена пользователем.
- `waiting` — функция включена, платформа поддерживает механизм, но условия ещё не выполнены (либо платформа уже задаёт более подходящее значение).
- `active` — наше вмешательство применено и подтверждено обратным чтением/фактическим ограничением.
- `limited` — вмешательство ослаблено/снято приоритетным механизмом (Sustain, термозащита, давление памяти, более строгий лимит платформы) либо платформа изменила параметр.
- `unavailable` — платформа не предоставляет нужный механизм (нет cgroup, PSI, CPUFreq, thermal trip, blk-throttle, ConfigFS/UDC).
- `error` — ошибка ядра; в `feature.<id>.error` хранится `errno`. Пока состояние `error`, координатор повторяет восстановление.

Причины (`reason`) для `unavailable`: `not_compiled`, `psi_unavailable`, `missing_cgroup`, `cpufreq_unavailable`, `thermal_zone_unavailable`, `thermal_trip_unavailable`, `no_device_configured`, `device_unavailable`, `io_controller_unavailable`.

## Подсистемы

### frameguard

| Атрибут | Доступ | Диапазон | По умолчанию |
|---|---|---|---|
| `enabled` | RW | 0/1 | 0 |
| `target_percent` | RW | 10–60 (шаг 5) | 30 |
| `hold_ms` | RW | 200–2000 (шаг 100) | 600 |
| `state` | RO | enum | disabled |
| `readback` | RO | kv | — |
| `reset` | WO | 1 | — |

`readback`: `cgroup`, `requested_util` (0..1024), `requested_percent`, `effective_util`, `applied_by_lipton`, `hold_remaining_ms`, `read_error`.
Атрибут проецируется в `cpu.uclamp.min` выбранной cgroup (`top-app`, иначе `foreground`). Значения платформы выше нашего не перезаписываются.

### continuity

| Атрибут | Доступ | Диапазон | По умолчанию |
|---|---|---|---|
| `enabled` | RW | 0/1 | 0 |
| `budget_mb` | RW | 16–1024 (шаг 16) | 256 |
| `state` | RO | enum | disabled |
| `readback` | RO | kv | — |
| `reset` | WO | 1 | — |

`readback`: `configured_budget_mb`, `effective_budget_bytes`, `share_bytes`, `pressure_scaled`, для `top_app`/`foreground`: `.present`, `.current_bytes`, `.low_bytes`, `.applied_bytes`, `.saved_low_bytes`, `.refault_file_bytes`, `.refault_rate_bps`.
Запись идёт в `memory.low` (cgroup v2) через `page_counter_set_low()`.

### predict

| Атрибут | Доступ | Диапазон | По умолчанию |
|---|---|---|---|
| `enabled` | RW | 0/1 | 0 |
| `readahead_mb` | RW | 4–128 (шаг 4) | 32 |
| `activity` | WO | `idle`, `learning`, `prefetching`, `limited` | — |
| `budget` | RO | kv | `allowed=0 max_read_mb=0 reason=agent_inactive` |
| `readback` | RO | kv | — |
| `state` | RO | enum | disabled |
| `reset` | WO | 1 | — |

`budget`: `allowed` (0/1), `max_read_mb`, `reason` (`ok`, `sustain_priority`, `memory_pressure`, `io_pressure`, `psi_unavailable`).
`readback`: `allowed`, `budget_mb`, `budget_reason`, `agent`, `heartbeat_age_ms`, `agent_ttl_ms` (15000).
`activity` обновляет heartbeat и sync-состояние ядра. Бюджет обнуляется при `sustain_state=active/limited`, PSI `mem some/full` или `io some`. Ядро не хранит пути и профили.

### sustain

| Атрибут | Доступ | Диапазон | По умолчанию |
|---|---|---|---|
| `enabled` | RW | 0/1 | 0 |
| `warm_cap_percent` | RW | 50–95 (шаг 5) | 80 |
| `hot_cap_percent` | RW | 30–90 (шаг 5) | 60 |
| `warm_margin_c` | RW | 5–30 (шаг 1) | 15 |
| `hot_margin_c` | RW | 2–25 (шаг 1) | 6 |
| `enter_ms` | RW | 500–15000 (шаг 500) | 3000 |
| `exit_ms` | RW | 500–30000 (шаг 500) | 5000 |
| `state`, `readback` | RO | — | — |
| `reset` | WO | 1 | — |

Кросс-проверки: `hot_cap_percent < warm_cap_percent`, `hot_margin_c < warm_margin_c`; при нарушении запись отклоняется с `-ERANGE`.
`readback`: `zone`, `temp_mc`, `base_trip_mc`, `warm_threshold_mc`, `hot_threshold_mc`, `level`, `zones_seen`, `zones_relevant`, `warm_pending_ms`, `cool_pending_ms`, для каждого policy: `policy.cpu`, `.min_freq_khz`, `.max_freq_khz`, `.requested_cap_khz`, `.effective_max_khz`.
Используется стандартный `freq_qos` maximum-frequency запрос; штатные ограничители остаются в силе.

### storage

| Атрибут | Доступ | Диапазон | По умолчанию |
|---|---|---|---|
| `enabled` | RW | 0/1 | 0 |
| `write_cap_mb` | RW | 8–256 (шаг 8) | 48 |
| `hold_ms` | RW | 200–5000 (шаг 100) | 1000 |
| `device` | RW | `major:minor` не-раздельного блочного устройства | `0:0` |
| `state`, `readback` | RO | — | — |
| `reset` | WO | 1 | — |

`device` проверяется на формат `%u:%u`, `major ≤ 4095`, `minor ≤ 0xfffff`, `major=0` допустим только вместе с `minor=0`. Реальное существование устройства и применимость `blk-throttle` проверяются при проходе политики (`ENODEV`/`EOPNOTSUPP` → `unavailable/error`).
`readback`: `device`, `configured_cap_bytes`, `hold_ms`, `applied_by_lipton`, `last_current_unlimited`, `last_current_wbps_bytes`, `saved_baseline_unlimited`, `saved_baseline_wbps_bytes`, `lipton_applied_wbps_bytes`, `applied.unlimited/rbps_bytes/wbps_bytes/riops/wiops`, `hold_remaining_ms`.
Меняется только `wbps` через `io.max`-путь blk-throttle; чтение и `fsync` не отключаются.

### imagedrive (capability)

`/sys/kernel/lipton/imagedrive/imagedrive_available` (RO, `1` при сборке с `CONFIG_LIPTON_USB_IMAGEDRIVE`) и `imagedrive_implementation` (`configfs_mass_storage_userspace`). Сам виртуальный накопитель управляется только root-помощником.

## Протокол помощника (`/data/app/.../lib/arm64/liblipton_helper.so`)

Помощник принимает только фиксированные команды; приложение передаёт только проверенные целочисленные параметры через sysfs и путь образа в stdin для `imagedrive start`.

- `imagedrive status` → `available=`, `configfs=`, `gadget_root=`, `udc_count=`, `udc.N=`, `state=inactive|active|stale|recovery_required|unavailable`, `active_file=`, `active_udc=`, `original_udc=` (`stale`/`recovery_required` требуют `restore`).
- `imagedrive start` (путь из stdin) → `result=ok`, `state=active`, `udc=`, `file=`, `size_bytes=`, `read_only=1` или `result=error`, `error=<token>`.
- `imagedrive stop` → отвязать UDC, удалить только наш gadget, вернуть исходный gadget на UDC; `result=ok`, `state=inactive` либо ошибка.
- `imagedrive restore` → очистка осиротевшего gadget/состояния и восстановление исходного UDC; безопасно при перезагрузке.
- `predict daemon` → демонизирует агент; `predict run` — foreground для отладки; `predict stop` — SIGTERM только процессу, чей `/proc/<pid>/cmdline` подтверждает `predict daemon|run`.
- `predict status` → `agent_running`, `agent_pid`, `profile_header`, `profile_ttl_sec`, `transition_ttl_sec`, `min_transition_count`, `app_profiles`, `transitions`, `transition=A->B count=N age_sec=M`, `worker.*`.
- `predict clear` → останавливает агента и удаляет `profiles.db`, `status`, временные файлы.

Файлы состояния: `/data/adb/lipton/` (0700), `imagedrive.state` (0600), `predict/` (0700), `predict/profiles.db` (0600, ≤2 МиБ), `predict/agent.pid`, `predict/status`.

## Ошибки и безопасность

- Неверные значения sysfs отклоняются с `-EINVAL`/`-ERANGE`; ошибки доступа — `-EACCES/-EPERM`; отсутствие группы — `-ENOENT`; недоступный механизм — `-EOPNOTSUPP`.
- Помощник не запускает shell, не принимает произвольные sysfs-пути и не предоставляет блочные устройства. Путь образа не попадает в командную строку shell.
- При несовпадении `protocol_version` LiptonManager показывает данные, но не изменяет настройки.
