# LiptonKernel 6.1.195 Public Edition — сборка и установка

## 1. Расположение на сервере сборки

- Ядро (git worktree, ветка `lipton/6.1.195-public`): `/srv/peridot-kernel-port/lipton-6.1.195-public/src`
- Каталог сборки ядра: `/srv/peridot-kernel-port/lipton-6.1.195-public/out`
- APK/AnyKernel: `/srv/peridot-kernel-port/lipton-6.1.195-public/dist/`
- Упаковка AnyKernel: `/srv/peridot-kernel-port/lipton-6.1.195-public/package/`
- Помощник (C, ARM64): `/srv/peridot-kernel-port/lipton-6.1.195-public/native/`
- LiptonManager (Kotlin/Compose): `/srv/peridot-kernel-port/lipton-manager-public/`

## 2. Сборка ядра

Зависимости: Clang/LLD из Neutron, `pahole`, `ccache`, GNU make, Python3, `libssl-dev`, `flex`, `bison`, `bc`, `cpio`, `lz4`.

```bash
cd /srv/peridot-kernel-port/lipton-6.1.195-public
# В рабочем дереве KernelSU уже подключён symlink-ами:
#   src/KernelSU -> /srv/peridot-kernel-port/lipton-6.1.194-universal/src/KernelSU
#   src/drivers/kernelsu -> ../KernelSU/kernel
# Для чистой копии подготовьте KernelSU-Next 3.4.2 и создайте symlink drivers/kernelsu -> ../KernelSU/kernel.
bash build.sh lipton_peridot_universal_defconfig
bash build.sh olddefconfig
bash build.sh Image
```

`build.sh` выставляет `ARCH=arm64 LLVM=1 LLVM_IAS=1`, `CC="ccache clang"`, `O="$PWD/out"`, `-j4`. Результат: `out/arch/arm64/boot/Image`.

Проверки после сборки:

```bash
# Экспортируемые таблицы должны быть идентичны baseline Universal Keemun
cmp -s out/Module.symvers ../lipton-6.1.195-universal/out/Module.symvers && echo OK
cmp -s out/vmlinux.symvers ../lipton-6.1.195-universal/out/vmlinux.symvers && echo OK

# BTF-дифф структур
python3 ../lipton-6.1.195-infinity/btfdiff.py \
  ../lipton-6.1.195-universal/out/vmlinux out/vmlinux

# KABI checker (пример для LineageOS 24 sample)
gcc -O2 -o /tmp/lipton_kabi ../lipton-6.1.195-infinity/lipton_kabi_check.c
/tmp/lipton_kabi -k out/vmlinux.symvers \
  -v 'SMP preempt mod_unload modversions aarch64' \
  -m vendor_boot=../compat-audit/samples/los24/rd \
  -m vendor_dlkm=../compat-audit/samples/los24/vendor_dlkm \
  -m system_dlkm=../compat-audit/samples/los24/system_dlkm
```

## 3. Сборка помощника (ARM64, NDK)

```bash
cd /srv/peridot-kernel-port/lipton-6.1.195-public/native
CC=/srv/peridot-kernel-port/lipton-android-sdk.wHTjCw64/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android26-clang
"$CC" -D_GNU_SOURCE -O2 -g0 -Wall -Wextra -Werror -fPIE -pie \
  -Wl,-z,relro,-z,now -Wl,--build-id=sha1 -s \
  -o liblipton_helper.so main.c imagedrive.c predict_agent.c
```

Скопируйте `liblipton_helper.so` в `lipton-manager-public/app/src/main/jniLibs/arm64-v8a/` перед сборкой APK. Это PIE-исполняемый файл, упакованный как native lib; `useLegacyPackaging = true` в `app/build.gradle.kts` обеспечивает извлечение с `extractNativeLibs=true`, а PackageManager Android выдаёт исполняемый бит.

## 4. Сборка LiptonManager

```bash
cd /srv/peridot-kernel-port/lipton-manager-public
export JAVA_HOME=/srv/peridot-kernel-port/lipton-android-sdk.wHTjCw64/jdk
export ANDROID_HOME=/srv/peridot-kernel-port/lipton-android-sdk.wHTjCw64/sdk
export PATH="$JAVA_HOME/bin:/srv/peridot-kernel-port/lipton-android-sdk.wHTjCw64/gradle-8.11.1/bin:$PATH"
gradle --offline --no-daemon assembleRelease
# APK: app/build/outputs/apk/release/app-release.apk
```

Release-сборка подписана debug-ключом среды сборки; для публикации замените `signingConfig` на собственный release-ключ. LintVital отключён, потому что в офлайн-кэше сервера нет `lint-gradle:31.9.2`.

## 5. Упаковка AnyKernel3

```bash
cd /srv/peridot-kernel-port/lipton-6.1.195-public
cp out/arch/arm64/boot/Image package/Image
cp out/vmlinux.symvers package/tools/vmlinux.symvers
(cd package && zip -r -9 ../dist/LiptonKernel-6.1.195-Public.zip \
  anykernel.sh META-INF tools Image LICENSE.txt)
```

Установщик проверяет ABI модулей на устройстве через `lipton_kabi_check -k tools/vmlinux.symvers` и пишет только `boot$slot`. Он не меняет `vendor_boot`, `vendor_dlkm`, `system_dlkm`, `init_boot`, `dtbo`, удаляет возможный `lipton.disp_oc` из cmdline и не включает OC.

## 6. Установка (после резервной копии boot на устройстве)

1. Скопируйте на телефон `LiptonKernel-6.1.195-Public.zip` и `LiptonManager-1.0.0-public.apk`.
2. В recovery (OrangeFox/TWRP) прошейте ZIP. При несовместимом ABI установка должна безопасно прерваться до записи `boot`.
3. После загрузки установите APK `LiptonManager-1.0.0-public.apk` (обновление поверх 0.3.2 с versionCode 6), выдайте root в KernelSU-Next.
4. При первом запуске приложение выполнит миграцию старых настроек: остановит старый rescue-демон 90 Гц, удалит OC-флаги, вернёт частоты экрана/CPU/GPU в штатный режим.
5. Все новые функции по умолчанию выключены; включайте по одной и проверяйте состояние/readback.
6. Для USB ImageDrive: выберите локальный ISO/IMG во внутренней памяти, подключите кабель передачи данных, нажмите включение, затем обязательно «Отключить накопитель» перед извлечением.

**Сборка не прошивалась на устройстве.** Перед использованием на основном телефоне сохраните резервную копию stock `boot`/`init_boot`.
