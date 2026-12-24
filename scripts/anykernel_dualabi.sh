#!/bin/sh
# LiptonKernel-6.1.195-Keemun AnyKernel3 Installer (POCO F6 / peridot, SM8635)
# Flashes Image ONLY to boot$slot after verifying the full kernel <-> ROM module
# ABI contract (vermagic tail, closed import/export graph, per-symbol CRCs).
# Never modifies vendor_boot, vendor_dlkm, system_dlkm, init_boot, or dtbo.
#
# Universal Display OC (up to 144 Hz, in-vmlinux live-DT, OFF by default):
#   Opt-in by renaming zip to contain "144Hz" OR creating /data/adb/lipton_disp_oc_144
#   (or /sdcard/lipton_disp_oc_144) before flashing.
#   Opt-out / reset to stock 120 Hz: flash default zip or create /data/adb/lipton_disp_oc_off.

properties() { '
kernel.string=LiptonKernel-6.1.195-Keemun (peridot; KSUN3.4.2)
do.devicecheck=1
do.modules=0
do.systemless=0
do.cleanup=1
do.cleanuponabort=1
device.name1=peridot
device.name2=Peridot
'; }

block=boot
is_slot_device=auto
ramdisk_compression=auto
patch_vbmeta_flag=0
no_magisk_check=1

. tools/ak3-core.sh

if [ ! -L /dev/block/bootdevice/by-name/init_boot_a ] && [ ! -L /dev/block/by-name/init_boot_a ]; then
  abort "Expected Peridot GKI v4 layout with separate init_boot partition."
fi

KABI_BIN="$home/tools/lipton_kabi_check"
KABI_VERMAGIC="SMP preempt mod_unload modversions aarch64"
KABI_TMP=$(mktemp -d "$home/kabi.XXXXXX") || abort "Unable to allocate ABI workspace."
MNT_VDLKM=""
MNT_SDLKM=""

kabi_cleanup() {
  if [ -n "$MNT_VDLKM" ]; then umount "$MNT_VDLKM" || abort "Cannot unmount vendor_dlkm"; fi
  if [ -n "$MNT_SDLKM" ]; then umount "$MNT_SDLKM" || abort "Cannot unmount system_dlkm"; fi
  rm -rf "$KABI_TMP" 2>/dev/null || true
}

kabi_abort() {
  kabi_cleanup
  abort "$1"
}

has_ko() {
  [ -d "$1" ] || return 1
  find "$1" -maxdepth 4 -name '*.ko' 2>/dev/null | head -n 1 | grep -q '\.ko$'
}

find_blk() {
  for cand in "$@"; do
    if [ -b "$cand" ] || [ -L "$cand" ]; then
      echo "$cand"
      return 0
    fi
  done
  return 1
}

mount_ro_part() {
  blk="$1"
  dst="$2"
  mkdir -p "$dst"
  for fstype in auto erofs ext4; do
    if [ "$fstype" = "auto" ]; then
      mount -o ro "$blk" "$dst" 2>/dev/null && return 0
    else
      mount -t "$fstype" -o ro "$blk" "$dst" 2>/dev/null && return 0
    fi
  done
  return 1
}

if [ ! -x "$KABI_BIN" ]; then
  chmod 0755 "$KABI_BIN" 2>/dev/null || true
fi
if [ ! -x "$KABI_BIN" ]; then
  kabi_abort "Missing lipton_kabi_check in installer package!"
fi
case "$slot" in _a|_b) ;; *) kabi_abort "Could not determine A/B target slot." ;; esac

ui_print " "
ui_print "=== LiptonKernel-6.1.195-Keemun ==="
ui_print "Target slot: ${slot:-none} (Image-only -> boot${slot}; vendor partitions untouched)"

mkdir -p "$KABI_TMP/vb_work" "$KABI_TMP/vb_rd"

KABI_ARGS=""
HAVE_VB=0
HAVE_VDLKM=0
HAVE_SDLKM=0

# 1. Inspect vendor_boot ramdisk modules (read-only copy from block device)
VB_BLK=$(find_blk \
  "/dev/block/bootdevice/by-name/vendor_boot${slot}" \
  "/dev/block/by-name/vendor_boot${slot}" || true)

if [ -n "$VB_BLK" ]; then
  ui_print "- Inspecting vendor_boot${slot} ramdisk..."
  if (
    cd "$KABI_TMP/vb_work" || exit 1
    "$bin/magiskboot" unpack -h "$VB_BLK" >/dev/null 2>&1 || exit 1
    idx=0
    for rd in ramdisk.cpio vendor_ramdisk/*.cpio vendor_ramdisk*; do
      [ -f "$rd" ] || continue
      idx=$((idx + 1))
      dec="$KABI_TMP/vb_work/dec_${idx}.cpio"
      if "$bin/magiskboot" decompress "$rd" "$dec" >/dev/null 2>&1 && [ -s "$dec" ]; then
        (cd "$KABI_TMP/vb_rd" && cpio -d -F "$dec" -i '*.ko' >/dev/null 2>&1) || exit 1
      else
        (cd "$KABI_TMP/vb_rd" && cpio -d -F "$KABI_TMP/vb_work/$rd" -i '*.ko' >/dev/null 2>&1) || exit 1
      fi
    done
  ); then
    if has_ko "$KABI_TMP/vb_rd"; then
      HAVE_VB=1
      KABI_ARGS="$KABI_ARGS -m vendor_boot=$KABI_TMP/vb_rd"
    fi
  fi
fi

# Check whether currently mounted /vendor_dlkm & /system_dlkm belong to target slot
ACTIVE_SLOT="$(getprop ro.boot.slot_suffix 2>/dev/null || true)"
USE_MOUNTED=0
if [ "$slot" = "$ACTIVE_SLOT" ]; then
  USE_MOUNTED=1
fi

# 2. Inspect vendor_dlkm modules (prefer already mounted if same slot, else mount read-only)
if [ "$USE_MOUNTED" -eq 1 ] && has_ko "/vendor_dlkm/lib/modules"; then
  HAVE_VDLKM=1
  KABI_ARGS="$KABI_ARGS -m vendor_dlkm=/vendor_dlkm/lib/modules"
  ui_print "- Using mounted /vendor_dlkm/lib/modules"
else
  VD_BLK=$(find_blk \
    "/dev/block/mapper/vendor_dlkm${slot}" \
    "/dev/block/bootdevice/by-name/vendor_dlkm${slot}" \
    "/dev/block/by-name/vendor_dlkm${slot}" || true)
  if [ -n "$VD_BLK" ]; then
    if mount_ro_part "$VD_BLK" "$KABI_TMP/vdlkm_mnt"; then
      MNT_VDLKM="$KABI_TMP/vdlkm_mnt"
      if has_ko "$MNT_VDLKM"; then
        HAVE_VDLKM=1
        KABI_ARGS="$KABI_ARGS -m vendor_dlkm=$MNT_VDLKM"
        ui_print "- Mounted vendor_dlkm${slot} read-only"
      fi
    else
      ui_print "! Could not mount vendor_dlkm${slot} ($VD_BLK) read-only"
    fi
  fi
fi

# 3. Inspect system_dlkm modules (prefer already mounted if same slot, else mount read-only)
SD_BLK=""
if [ "$USE_MOUNTED" -eq 1 ] && has_ko "/system_dlkm/lib/modules"; then
  HAVE_SDLKM=1
  KABI_ARGS="$KABI_ARGS -m system_dlkm=/system_dlkm/lib/modules"
  ui_print "- Using mounted /system_dlkm/lib/modules"
else
  SD_BLK=$(find_blk \
    "/dev/block/mapper/system_dlkm${slot}" \
    "/dev/block/bootdevice/by-name/system_dlkm${slot}" \
    "/dev/block/by-name/system_dlkm${slot}" || true)
  if [ -n "$SD_BLK" ]; then
    if mount_ro_part "$SD_BLK" "$KABI_TMP/sdlkm_mnt"; then
      MNT_SDLKM="$KABI_TMP/sdlkm_mnt"
      if has_ko "$MNT_SDLKM"; then
        HAVE_SDLKM=1
        KABI_ARGS="$KABI_ARGS -m system_dlkm=$MNT_SDLKM"
        ui_print "- Mounted system_dlkm${slot} read-only"
      fi
    else
      ui_print "! Could not mount system_dlkm${slot} ($SD_BLK) read-only"
    fi
  fi
fi

# Fail closed if we cannot inspect the target ROM's modules!
if [ "$HAVE_VB$HAVE_VDLKM$HAVE_SDLKM" != 111 ]; then
  kabi_abort "Incomplete target modules: vendor_boot=$HAVE_VB vendor_dlkm=$HAVE_VDLKM system_dlkm=$HAVE_SDLKM. No boot write."
fi

ui_print "- Verifying closed symbol graph, CRCs, and vermagic..."
PROFILE=""
for candidate in Universal Infinity Clover; do
  profile_dir="$home/profiles/$candidate"
  (cd "$profile_dir" && sha256sum -c SHA256SUMS >/dev/null) || kabi_abort "Damaged $candidate profile."
  KABI_OUT="$KABI_TMP/$candidate.txt"
  "$KABI_BIN" -k "$profile_dir/vmlinux.symvers" -v "$KABI_VERMAGIC" $KABI_ARGS > "$KABI_OUT" 2>&1
  rc=$?
  ui_print "- $candidate: $(tail -n 1 "$KABI_OUT")"
  case "$rc" in
    0) PROFILE="$candidate"; break ;;
    1) continue ;;
    *) kabi_abort "ABI checker failed (rc=$rc). No boot write." ;;
  esac
done

if [ -z "$PROFILE" ]; then
  for candidate in Universal Infinity Clover; do
    ui_print "- $candidate mismatches:"
    head -n 12 "$KABI_TMP/$candidate.txt" | while IFS= read -r line; do ui_print "  $line"; done
  done
  kabi_abort "Incompatible ROM vendor ABI — installation safely aborted."
fi

kabi_cleanup
ui_print "=== $PROFILE ABI VERIFIED (0 CRC mismatches, 0 unresolved) ==="
if [ "${LIPTON_CHECK_ONLY:-0}" = 1 ]; then
  ui_print "Check only: no boot write."
  exit 0
fi
mv "$home/profiles/$PROFILE/Image" "$home/Image" || abort "Unable to stage Image."
ui_print "Installing LiptonKernel-6.1.195-Keemun Image (ABI: $PROFILE) to boot${slot}..."

split_boot

# Optional cross-ROM universal 144 Hz live-DT display OC opt-in (OFF by default)
DISP_OC_FPS=0
if [ -f /data/adb/lipton_disp_oc_off ] || [ -f /sdcard/lipton_disp_oc_off ]; then
  DISP_OC_FPS=0
elif [ -f /data/adb/lipton_disp_oc_144 ] || [ -f /sdcard/lipton_disp_oc_144 ] || \
     echo "${ZIPFILE:-}" | grep -iq '144hz'; then
  DISP_OC_FPS=144
fi

if [ "$DISP_OC_FPS" -gt 0 ]; then
  ui_print "- Universal Display OC opt-in active: lipton.disp_oc=${DISP_OC_FPS} (in-vmlinux live-DT)"
  patch_cmdline "lipton.disp_oc=" "lipton.disp_oc=${DISP_OC_FPS}"
else
  patch_cmdline "lipton.disp_oc=" ""
  ui_print "- Display mode: stock 60/90/120 Hz (opt-in 144 Hz via '144Hz' zip name or /data/adb/lipton_disp_oc_144)"
fi

flash_boot
