// SPDX-License-Identifier: GPL-2.0-only
/*
 * LiptonKernel Stealth Engine — 10 Kernel-Level Anti-Detection Methods
 *
 * Strictly scoped to untrusted application UIDs (uid >= 10000, excluding
 * system/root/shell/init and cryptographically verified LiptonManager) so
 * platform daemons, ADB, LiptonSU/SukiSU/KSUN, and LiptonManager are never
 * disrupted. Zero exported struct modifications and zero KMI CRC impact.
 */

#define pr_fmt(fmt) "lipton_stealth: " fmt

#include <linux/atomic.h>
#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kernfs.h>
#include <linux/kobject.h>
#include <linux/lipton_stealth.h>
#include <linux/magic.h>
#include <linux/mm.h>
#include <linux/mm_inline.h>
#include <linux/mount.h>
#include <linux/namei.h>
#include <linux/path.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/statfs.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/uidgid.h>
#include <linux/utsname.h>
#include <net/af_unix.h>
#include <net/sock.h>

#ifndef EROFS_SUPER_MAGIC_V1
#define EROFS_SUPER_MAGIC_V1	0xE0F5E1E2
#endif
#ifndef OVERLAYFS_SUPER_MAGIC
#define OVERLAYFS_SUPER_MAGIC	0x794c7630
#endif
#ifndef EXT4_SUPER_MAGIC
#define EXT4_SUPER_MAGIC	0xEF53
#endif

#ifdef CONFIG_KSU
extern bool ksu_uid_should_umount(uid_t uid);
#endif

static atomic_t stealth_mask = ATOMIC_INIT(LIPTON_STEALTH_ALL);
static atomic64_t stealth_hits[LIPTON_STEALTH_COUNT];

static DEFINE_SPINLOCK(spoof_lock);
static char spoof_release[65] = "6.1.196-android14-11-g9d4a2e1f8c30-ab12485912";
static char spoof_version[65] = "#1 SMP PREEMPT Thu Dec 18 09:14:22 UTC 2026";

static const char *const method_names[LIPTON_STEALTH_COUNT] = {
	"bootloader",
	"maps",
	"mounts",
	"fds",
	"uname_taint",
	"selinux",
	"sysfs_syms",
	"dmesg",
	"net_unix",
	"vfs_statfs",
};

static inline bool has_ci_substr(const char *hay, const char *needle)
{
	size_t nlen;
	const char *p;

	if (!hay || !needle || !*needle)
		return false;
	nlen = strlen(needle);
	for (p = hay; *p; p++) {
		if (!strncasecmp(p, needle, nlen))
			return true;
	}
	return false;
}

bool lipton_stealth_should_hide(void)
{
	u32 uid, appid, mgr;

	if (unlikely(!current || (current->flags & PF_KTHREAD)))
		return false;
	uid = from_kuid(&init_user_ns, current_uid());
	appid = uid % 100000U;
	/* Never hide from root, system, radio, shell/adbd, or low UIDs */
	if (appid < 10000U)
		return false;
	/* Never hide from cryptographically verified LiptonManager */
	mgr = lipton_ipc_verified_uid();
	if (mgr && uid == mgr)
		return false;
	return true;
}

bool lipton_stealth_enabled(u32 bit)
{
	return (atomic_read(&stealth_mask) & bit) != 0;
}

void lipton_stealth_hit(u32 idx)
{
	if (idx < LIPTON_STEALTH_COUNT)
		atomic64_inc(&stealth_hits[idx]);
}

/* -------------------- Method 1: Bootloader & Verified Boot -------------------- */

static bool is_strip_boot_key(const char *tok, size_t len)
{
	static const char *const drop_prefixes[] = {
		"lipton.",
		"ksu.",
		"susfs.",
		"magisk.",
		"apatch.",
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(drop_prefixes); i++) {
		size_t pl = strlen(drop_prefixes[i]);

		if (len >= pl && !strncmp(tok, drop_prefixes[i], pl))
			return true;
	}
	return false;
}

struct kv_spoof {
	const char *key;
	const char *val;
};

static const struct kv_spoof boot_spoofs[] = {
	{ "androidboot.verifiedbootstate", "green" },
	{ "androidboot.vbmeta.device_state", "locked" },
	{ "androidboot.flash.locked", "1" },
	{ "androidboot.warranty_bit", "0" },
	{ "androidboot.veritymode", "enforcing" },
	{ "androidboot.oem_unlock_supported", "0" },
	{ "ro.boot.verifiedbootstate", "green" },
	{ "ro.boot.vbmeta.device_state", "locked" },
	{ "ro.boot.flash.locked", "1" },
};

static const char *lookup_boot_spoof(const char *key, size_t klen)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(boot_spoofs); i++) {
		if (strlen(boot_spoofs[i].key) == klen &&
		    !strncmp(key, boot_spoofs[i].key, klen))
			return boot_spoofs[i].val;
	}
	return NULL;
}

bool lipton_stealth_cmdline_show(struct seq_file *m, const char *cmdline)
{
	const char *p = cmdline;
	bool first = true;

	if (!cmdline || !lipton_stealth_enabled(LIPTON_STEALTH_BOOTLOADER) ||
	    !lipton_stealth_should_hide())
		return false;

	lipton_stealth_hit(0);
	while (*p) {
		const char *end, *eq;
		size_t tlen;

		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		end = p;
		while (*end && *end != ' ' && *end != '\t')
			end++;
		tlen = end - p;

		if (!is_strip_boot_key(p, tlen)) {
			eq = memchr(p, '=', tlen);
			if (!first)
				seq_putc(m, ' ');
			first = false;
			if (eq) {
				const char *sv = lookup_boot_spoof(p, eq - p);

				if (sv) {
					seq_write(m, p, (eq - p) + 1);
					seq_puts(m, sv);
				} else {
					seq_write(m, p, tlen);
				}
			} else {
				seq_write(m, p, tlen);
			}
		}
		p = end;
	}
	seq_putc(m, '\n');
	return true;
}

bool lipton_stealth_bootconfig_show(struct seq_file *m, const char *bootcfg)
{
	const char *p = bootcfg;

	if (!bootcfg || !lipton_stealth_enabled(LIPTON_STEALTH_BOOTLOADER) ||
	    !lipton_stealth_should_hide())
		return false;

	lipton_stealth_hit(0);
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t llen = nl ? (size_t)(nl - p) : strlen(p);
		const char *eq = memchr(p, '=', llen);

		if (eq) {
			const char *ks = p;
			const char *ke = eq;

			while (ks < ke && (*ks == ' ' || *ks == '\t'))
				ks++;
			while (ke > ks && (ke[-1] == ' ' || ke[-1] == '\t'))
				ke--;

			if (!is_strip_boot_key(ks, ke - ks)) {
				const char *sv = lookup_boot_spoof(ks, ke - ks);

				if (sv) {
					seq_write(m, ks, ke - ks);
					seq_printf(m, " = \"%s\"\n", sv);
				} else {
					seq_write(m, p, llen);
					seq_putc(m, '\n');
				}
			}
		} else if (llen > 0) {
			seq_write(m, p, llen);
			seq_putc(m, '\n');
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	return true;
}

/* -------------------- Method 2: /proc/<pid>/maps & smaps -------------------- */

static bool path_has_root_artifact(const char *p)
{
	static const char *const needles[] = {
		"/data/adb",
		"/debug_ramdisk",
		"magisk",
		"zygisk",
		"lsposed",
		"lspd",
		"riru",
		"shamiko",
		"susfs",
		"liptonsu",
		"lsud",
		"ksud",
		"kernelsu",
		"sukisu",
		"apatch",
		"frida",
		"xposed",
		"edxposed",
		"libzygisk",
	};
	int i;

	if (!p || !*p)
		return false;
	for (i = 0; i < ARRAY_SIZE(needles); i++) {
		if (has_ci_substr(p, needles[i]))
			return true;
	}
	return false;
}

bool lipton_stealth_hide_vma(struct vm_area_struct *vma)
{
	char buf[256];
	char *path;
#ifdef CONFIG_ANON_VMA_NAME
	struct anon_vma_name *anon;
#endif

	if (!vma || !lipton_stealth_enabled(LIPTON_STEALTH_MAPS) ||
	    !lipton_stealth_should_hide())
		return false;

	if (vma->vm_file) {
		path = d_path(&vma->vm_file->f_path, buf, sizeof(buf));
		if (!IS_ERR(path) && path_has_root_artifact(path)) {
			lipton_stealth_hit(1);
			return true;
		}
		return false;
	}

	/*
	 * Android GKI pgsize_migration (init_pad_vma) copies a file-backed VMA
	 * onto the stack, clears vm_file=NULL and sets vm_ops=&pad_vma_ops
	 * without zeroing the unioned shared.rb / anon_name field (leaving
	 * anon_name == 0x1 / RB_BLACK). Never query anon_vma_name() when
	 * vm_ops is set or vm_mm is NULL, and validate virt_addr_valid(anon).
	 */
#ifdef CONFIG_ANON_VMA_NAME
	if (!vma->vm_ops && vma->vm_mm) {
		anon = anon_vma_name(vma);
		if (anon && virt_addr_valid(anon) && anon->name[0] &&
		    path_has_root_artifact(anon->name)) {
			lipton_stealth_hit(1);
			return true;
		}
	}
#endif

	return false;
}

/* -------------------- Method 3: /proc/<pid>/mounts, mountinfo & auto-umount -------------------- */

void lipton_stealth_on_setresuid(uid_t old_uid, uid_t new_uid)
{
	u32 appid;
	struct cred *priv_cred = NULL;
	const struct cred *old_cred;

	if (old_uid != 0 || !lipton_stealth_enabled(LIPTON_STEALTH_MOUNTS))
		return;
	appid = new_uid % 100000U;
	if (!((appid >= 10000U && appid <= 19999U) || appid >= 90000U))
		return;
#ifdef CONFIG_KSU
	/* Never unmount modules for KSU manager or root-allowed apps */
	if (appid < 90000U && !ksu_uid_should_umount(new_uid))
		return;
#endif
	old_cred = lipton_ipc_enter_priv(&priv_cred);
	lipton_stealth_umount_app_modules();
	lipton_ipc_leave_priv(old_cred, priv_cred);
}

bool lipton_stealth_hide_mount(const char *devname, struct vfsmount *mnt,
			       struct super_block *sb)
{
	static const char *const bad_devs[] = {
		"/data/adb",
		"debug_ramdisk",
		"magisk",
		"susfs",
	};
	int i;

	if (!lipton_stealth_enabled(LIPTON_STEALTH_MOUNTS) ||
	    !lipton_stealth_should_hide())
		return false;

	/*
	 * Note: module/overlay mounts over /system, /vendor, /product, /apex,
	 * /data/adb are actually detached in each app's private mount namespace
	 * by lipton_stealth_umount_app_modules() so stat()/statx()/mountinfo
	 * remain 100% consistent. Only filter leftover /data/adb or debug_ramdisk
	 * paths here as a fallback; never fake-hide an active /system overlay.
	 */
	if (devname) {
		for (i = 0; i < ARRAY_SIZE(bad_devs); i++) {
			if (has_ci_substr(devname, bad_devs[i])) {
				lipton_stealth_hit(2);
				return true;
			}
		}
	}

	if (mnt && mnt->mnt_root) {
		char buf[128];
		struct path mp = { .mnt = mnt, .dentry = mnt->mnt_root };
		char *p = d_path(&mp, buf, sizeof(buf));

		if (!IS_ERR(p) &&
		    (!strncmp(p, "/data/adb", 9) ||
		     !strncmp(p, "/debug_ramdisk", 14))) {
			lipton_stealth_hit(2);
			return true;
		}
	}

	return false;
}

/* -------------------- Method 4: /proc/<pid>/fd sanitizer -------------------- */

bool lipton_stealth_hide_file(struct file *f)
{
	char buf[256];
	char *path;

	if (!f || !lipton_stealth_enabled(LIPTON_STEALTH_FDS) ||
	    !lipton_stealth_should_hide())
		return false;

	path = d_path(&f->f_path, buf, sizeof(buf));
	if (!IS_ERR(path) && path_has_root_artifact(path)) {
		lipton_stealth_hit(3);
		return true;
	}
	return false;
}

/* -------------------- Method 5: uname / /proc/version / tainted -------------------- */

void lipton_stealth_spoof_utsname(struct new_utsname *uts)
{
	unsigned long flags;

	if (!uts || !lipton_stealth_enabled(LIPTON_STEALTH_UNAME_TAINT) ||
	    !lipton_stealth_should_hide())
		return;

	spin_lock_irqsave(&spoof_lock, flags);
	strscpy(uts->release, spoof_release, sizeof(uts->release));
	strscpy(uts->version, spoof_version, sizeof(uts->version));
	spin_unlock_irqrestore(&spoof_lock, flags);
	lipton_stealth_hit(4);
}

void lipton_stealth_spoof_uts_sysctl(const char *procname, char *buf, size_t size)
{
	unsigned long flags;

	if (!procname || !buf || !size ||
	    !lipton_stealth_enabled(LIPTON_STEALTH_UNAME_TAINT) ||
	    !lipton_stealth_should_hide())
		return;

	if (!strcmp(procname, "osrelease")) {
		spin_lock_irqsave(&spoof_lock, flags);
		strscpy(buf, spoof_release, size);
		spin_unlock_irqrestore(&spoof_lock, flags);
		lipton_stealth_hit(4);
	} else if (!strcmp(procname, "version")) {
		spin_lock_irqsave(&spoof_lock, flags);
		strscpy(buf, spoof_version, size);
		spin_unlock_irqrestore(&spoof_lock, flags);
		lipton_stealth_hit(4);
	}
}

bool lipton_stealth_version_show(struct seq_file *m)
{
	unsigned long flags;
	char rel[65], ver[65];

	if (!lipton_stealth_enabled(LIPTON_STEALTH_UNAME_TAINT) ||
	    !lipton_stealth_should_hide())
		return false;

	spin_lock_irqsave(&spoof_lock, flags);
	strscpy(rel, spoof_release, sizeof(rel));
	strscpy(ver, spoof_version, sizeof(ver));
	spin_unlock_irqrestore(&spoof_lock, flags);

	seq_printf(m, "Linux version %s (build-user@build-host) (Android (11368308, +pgo, +bolt, +lto, +mlgo, based on r510928) clang version 18.0.0) %s\n",
		   rel, ver);
	lipton_stealth_hit(4);
	return true;
}

bool lipton_stealth_hide_taint(void)
{
	if (!lipton_stealth_enabled(LIPTON_STEALTH_UNAME_TAINT) ||
	    !lipton_stealth_should_hide())
		return false;
	lipton_stealth_hit(4);
	return true;
}

/* -------------------- Method 6: SELinux enforce & policy -------------------- */

bool lipton_stealth_force_enforcing(void)
{
	if (!lipton_stealth_enabled(LIPTON_STEALTH_SELINUX) ||
	    !lipton_stealth_should_hide())
		return false;
	lipton_stealth_hit(5);
	return true;
}

bool lipton_stealth_block_selinux_policy(void)
{
	if (!lipton_stealth_enabled(LIPTON_STEALTH_SELINUX) ||
	    !lipton_stealth_should_hide())
		return false;
	lipton_stealth_hit(5);
	return true;
}

bool lipton_stealth_block_selinux_ctx(const char *buf, size_t size)
{
	static const char *const bad_ctx[] = {
		":ksu:",
		":su:",
		":magisk:",
		":apatch:",
		":sukisu:",
		":lipton_img_file:",
		":ksu_file:",
		":zygisk:",
		":kpatch:",
	};
	char tmp[128];
	size_t n;
	int i;

	if (!buf || !size || !lipton_stealth_enabled(LIPTON_STEALTH_SELINUX) ||
	    !lipton_stealth_should_hide())
		return false;

	n = size < sizeof(tmp) - 1 ? size : sizeof(tmp) - 1;
	memcpy(tmp, buf, n);
	tmp[n] = '\0';
	for (i = 0; i < ARRAY_SIZE(bad_ctx); i++) {
		if (has_ci_substr(tmp, bad_ctx[i])) {
			lipton_stealth_hit(5);
			return true;
		}
	}
	return false;
}

/* -------------------- Method 7: kallsyms, modules, kernfs -------------------- */

bool lipton_stealth_hide_sym(const char *symname, const char *modname)
{
	static const char *const sym_prefixes[] = {
		"ksu_",
		"lipton_",
		"susfs_",
		"sus_",
		"kp_",
		"kpatch_",
		"sukisu_",
		"apatch_",
	};
	static const char *const sym_substrs[] = {
		"kernelsu",
		"ksu_",
		"susfs",
		"lipton_",
		"liptonsu",
		"sukisu",
		"kpatch",
		"apatch",
		"supercall",
	};
	int i;

	if (!lipton_stealth_enabled(LIPTON_STEALTH_SYSFS_SYMS) ||
	    !lipton_stealth_should_hide())
		return false;

	if (modname && *modname && lipton_stealth_hide_module(modname))
		return true;

	if (symname) {
		for (i = 0; i < ARRAY_SIZE(sym_prefixes); i++) {
			if (!strncmp(symname, sym_prefixes[i],
				     strlen(sym_prefixes[i]))) {
				lipton_stealth_hit(6);
				return true;
			}
		}
		for (i = 0; i < ARRAY_SIZE(sym_substrs); i++) {
			if (has_ci_substr(symname, sym_substrs[i])) {
				lipton_stealth_hit(6);
				return true;
			}
		}
	}
	return false;
}

bool lipton_stealth_hide_misc(const char *name)
{
	if (!name || !lipton_stealth_enabled(LIPTON_STEALTH_SYSFS_SYMS) ||
	    !lipton_stealth_should_hide())
		return false;
	if (has_ci_substr(name, "lipton") ||
	    has_ci_substr(name, "ksu") ||
	    has_ci_substr(name, "susfs") ||
	    has_ci_substr(name, "magisk") ||
	    has_ci_substr(name, "kpatch")) {
		lipton_stealth_hit(6);
		return true;
	}
	return false;
}

bool lipton_stealth_hide_module(const char *modname)
{
	if (!modname || !lipton_stealth_enabled(LIPTON_STEALTH_SYSFS_SYMS) ||
	    !lipton_stealth_should_hide())
		return false;

	if (has_ci_substr(modname, "susfs") ||
	    has_ci_substr(modname, "kernelsu") ||
	    has_ci_substr(modname, "lipton") ||
	    has_ci_substr(modname, "sukisu") ||
	    has_ci_substr(modname, "kpatch")) {
		lipton_stealth_hit(6);
		return true;
	}
	return false;
}

bool lipton_stealth_hide_kernfs(struct kernfs_node *parent, const char *name)
{
	if (!parent || !parent->name || !name ||
	    !lipton_stealth_enabled(LIPTON_STEALTH_SYSFS_SYMS) ||
	    !lipton_stealth_should_hide())
		return false;

	/* Hide /sys/kernel/lipton from untrusted apps (LiptonManager uses direct IPC) */
	if (!strcmp(parent->name, "kernel") && !strcmp(name, "lipton")) {
		lipton_stealth_hit(6);
		return true;
	}
	/* Hide /sys/fs/pstore crash/boot ramoops logs */
	if (!strcmp(parent->name, "fs") && !strcmp(name, "pstore")) {
		lipton_stealth_hit(6);
		return true;
	}
	/* Hide /sys/module/{susfs*,kernelsu*,lipton*,sukisu*,kpatch*} */
	if (!strcmp(parent->name, "module") &&
	    (has_ci_substr(name, "susfs") ||
	     has_ci_substr(name, "kernelsu") ||
	     has_ci_substr(name, "lipton") ||
	     has_ci_substr(name, "sukisu") ||
	     has_ci_substr(name, "kpatch"))) {
		lipton_stealth_hit(6);
		return true;
	}
	return false;
}

/* -------------------- Method 8: dmesg / syslog / /dev/kmsg -------------------- */

bool lipton_stealth_block_dmesg(void)
{
	if (!lipton_stealth_enabled(LIPTON_STEALTH_DMESG) ||
	    !lipton_stealth_should_hide())
		return false;
	lipton_stealth_hit(7);
	return true;
}

/* -------------------- Method 9: /proc/net/unix socket cloak -------------------- */

bool lipton_stealth_hide_unix(struct sock *s)
{
	struct unix_sock *u;
	char namebuf[128];
	int len;

	if (!s || !lipton_stealth_enabled(LIPTON_STEALTH_NET_UNIX) ||
	    !lipton_stealth_should_hide())
		return false;

	u = unix_sk(s);
	if (!u || !u->addr || u->addr->len <= (int)sizeof(short))
		return false;

	len = u->addr->len - (int)sizeof(short);
	if (len <= 0)
		return false;
	if (len >= (int)sizeof(namebuf))
		len = sizeof(namebuf) - 1;

	/* Handle both abstract (@name -> leading NUL) and path sockets */
	if (u->addr->name->sun_path[0] == '\0') {
		if (len <= 1)
			return false;
		memcpy(namebuf, u->addr->name->sun_path + 1, len - 1);
		namebuf[len - 1] = '\0';
	} else {
		memcpy(namebuf, u->addr->name->sun_path, len);
		namebuf[len] = '\0';
	}

	if (path_has_root_artifact(namebuf) ||
	    has_ci_substr(namebuf, "/omk/") ||
	    has_ci_substr(namebuf, "keystore/omk") ||
	    has_ci_substr(namebuf, "teesim") ||
	    has_ci_substr(namebuf, "trickystore") ||
	    has_ci_substr(namebuf, "tricky_store") ||
	    has_ci_substr(namebuf, "kpatch") ||
	    has_ci_substr(namebuf, "kp-next") ||
	    has_ci_substr(namebuf, "rezygisk") ||
	    has_ci_substr(namebuf, "lipton")) {
		lipton_stealth_hit(8);
		return true;
	}
	return false;
}

/* -------------------- Method 10: VFS path cloak, statfs, TracerPid -------------------- */

static bool match_exact_or_subpath(const char *path, const char *prefix)
{
	size_t pl = strlen(prefix);

	if (strncmp(path, prefix, pl) != 0)
		return false;
	return path[pl] == '\0' || path[pl] == '/';
}

bool lipton_stealth_hide_vfs_path(const char *pathname)
{
	static const char *const exact_paths[] = {
		"/data/adb",
		"/data/lipton_images",
		"/dev/lipton_fb",
		"/proc/config.gz",
		"/debug_ramdisk",
		"/su",
		"/sbin/su",
		"/system/bin/su",
		"/system/xbin/su",
		"/vendor/bin/su",
		"/product/bin/su",
		"/odm/bin/su",
		"/dev/socket/lsud",
		"/dev/socket/ksud",
		"/dev/socket/magisk",
	};
	int i;

	if (!pathname || pathname[0] != '/')
		return false;
	if (!lipton_stealth_should_hide())
		return false;

	/* Method 7 (dcache-safe sysfs cloak for /sys/kernel/lipton, pstore, root modules) */
	if (lipton_stealth_enabled(LIPTON_STEALTH_SYSFS_SYMS)) {
		if (match_exact_or_subpath(pathname, "/sys/kernel/lipton") ||
		    match_exact_or_subpath(pathname, "/sys/fs/pstore")) {
			lipton_stealth_hit(6);
			return true;
		}
		if (!strncmp(pathname, "/sys/module/", 12)) {
			const char *mod = pathname + 12;

			if (has_ci_substr(mod, "susfs") ||
			    has_ci_substr(mod, "kernelsu") ||
			    has_ci_substr(mod, "lipton") ||
			    has_ci_substr(mod, "sukisu") ||
			    has_ci_substr(mod, "kpatch")) {
				lipton_stealth_hit(6);
				return true;
			}
		}
	}

	if (!lipton_stealth_enabled(LIPTON_STEALTH_VFS_STATFS))
		return false;

	if (!strncmp(pathname, "/proc/susfs_", 12)) {
		lipton_stealth_hit(9);
		return true;
	}

	for (i = 0; i < ARRAY_SIZE(exact_paths); i++) {
		if (match_exact_or_subpath(pathname, exact_paths[i])) {
			lipton_stealth_hit(9);
			return true;
		}
	}
	return false;
}

bool lipton_stealth_hide_dirent(const char *name, int namlen)
{
	if (!name)
		return false;
	if (namlen == 13) {
		if ((!memcmp(name, "debug_ramdisk", 13) ||
		     !memcmp(name, "lipton_images", 13)) &&
		    lipton_stealth_enabled(LIPTON_STEALTH_VFS_STATFS) &&
		    lipton_stealth_should_hide()) {
			lipton_stealth_hit(9);
			return true;
		}
	} else if (namlen == 9) {
		if ((!memcmp(name, "lipton_fb", 9) ||
		     !memcmp(name, "config.gz", 9)) &&
		    lipton_stealth_enabled(LIPTON_STEALTH_VFS_STATFS) &&
		    lipton_stealth_should_hide()) {
			lipton_stealth_hit(9);
			return true;
		}
	}
	return false;
}

void lipton_stealth_fix_statfs(const struct path *path, struct kstatfs *buf)
{
	static unsigned long cached_root_magic;
	char pbuf[128];
	char *p;

	if (!path || !buf || buf->f_type != OVERLAYFS_SUPER_MAGIC)
		return;
	if (!lipton_stealth_enabled(LIPTON_STEALTH_VFS_STATFS) ||
	    !lipton_stealth_should_hide())
		return;

	p = d_path(path, pbuf, sizeof(pbuf));
	if (!IS_ERR(p) &&
	    (!strncmp(p, "/system", 7) || !strncmp(p, "/vendor", 7) ||
	     !strncmp(p, "/product", 8) || !strncmp(p, "/odm", 4) ||
	     !strncmp(p, "/apex", 5))) {
		unsigned long magic = READ_ONCE(cached_root_magic);

		if (!magic) {
			struct path rp;

			if (kern_path("/", LOOKUP_FOLLOW, &rp) == 0) {
				if (rp.dentry && rp.dentry->d_sb &&
				    rp.dentry->d_sb->s_magic != OVERLAYFS_SUPER_MAGIC)
					magic = rp.dentry->d_sb->s_magic;
				path_put(&rp);
			}
			if (!magic)
				magic = EXT4_SUPER_MAGIC;
			WRITE_ONCE(cached_root_magic, magic);
		}
		buf->f_type = magic;
		lipton_stealth_hit(9);
	}
}

bool lipton_stealth_hide_tracer(struct task_struct *task, pid_t tpid)
{
	if (!tpid || !lipton_stealth_enabled(LIPTON_STEALTH_VFS_STATFS) ||
	    !lipton_stealth_should_hide())
		return false;
	/* Only mask if an untrusted app checks its own status while traced */
	if (task && task->tgid == current->tgid) {
		lipton_stealth_hit(9);
		return true;
	}
	return false;
}

/* -------------------- Sysfs Control & Telemetry (/sys/kernel/lipton/stealth) -------------------- */

static ssize_t stealth_mask_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "0x%x\n", (unsigned int)atomic_read(&stealth_mask));
}

static ssize_t stealth_mask_store(struct kobject *kobj,
				  struct kobj_attribute *attr,
				  const char *buf, size_t count)
{
	u32 val;

	if (kstrtou32(buf, 0, &val))
		return -EINVAL;
	atomic_set(&stealth_mask, val & LIPTON_STEALTH_ALL);
	return count;
}

static ssize_t stealth_spoof_release_show(struct kobject *kobj,
					  struct kobj_attribute *attr, char *buf)
{
	unsigned long flags;
	char tmp[65];

	spin_lock_irqsave(&spoof_lock, flags);
	strscpy(tmp, spoof_release, sizeof(tmp));
	spin_unlock_irqrestore(&spoof_lock, flags);
	return sysfs_emit(buf, "%s\n", tmp);
}

static ssize_t stealth_spoof_release_store(struct kobject *kobj,
					   struct kobj_attribute *attr,
					   const char *buf, size_t count)
{
	unsigned long flags;
	size_t len = count;

	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
		len--;
	if (len == 0 || len >= sizeof(spoof_release))
		return -EINVAL;

	spin_lock_irqsave(&spoof_lock, flags);
	memcpy(spoof_release, buf, len);
	spoof_release[len] = '\0';
	spin_unlock_irqrestore(&spoof_lock, flags);
	return count;
}

static ssize_t stealth_status_show(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	u32 mask = (u32)atomic_read(&stealth_mask);
	u64 total = 0;
	int off = 0, i;
	unsigned long flags;
	char rel[65];

	for (i = 0; i < LIPTON_STEALTH_COUNT; i++)
		total += (u64)atomic64_read(&stealth_hits[i]);

	spin_lock_irqsave(&spoof_lock, flags);
	strscpy(rel, spoof_release, sizeof(rel));
	spin_unlock_irqrestore(&spoof_lock, flags);

	off += scnprintf(buf + off, PAGE_SIZE - off,
			 "mask=0x%x\n"
			 "methods=%d\n"
			 "total_hits=%llu\n"
			 "spoof_release=%s\n",
			 mask, LIPTON_STEALTH_COUNT, total, rel);
	for (i = 0; i < LIPTON_STEALTH_COUNT; i++) {
		off += scnprintf(buf + off, PAGE_SIZE - off,
				 "m%d.%s.enabled=%u\n"
				 "m%d.%s.hits=%lld\n",
				 i, method_names[i], (mask & BIT(i)) ? 1U : 0U,
				 i, method_names[i],
				 (long long)atomic64_read(&stealth_hits[i]));
	}
	return off;
}

static ssize_t stealth_reset_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	u32 val;
	int i;

	if (kstrtou32(buf, 10, &val) || val != 1)
		return -EINVAL;
	atomic_set(&stealth_mask, LIPTON_STEALTH_ALL);
	for (i = 0; i < LIPTON_STEALTH_COUNT; i++)
		atomic64_set(&stealth_hits[i], 0);
	return count;
}

static struct kobj_attribute stealth_mask_attr =
	__ATTR(mask, 0600, stealth_mask_show, stealth_mask_store);
static struct kobj_attribute stealth_spoof_release_attr =
	__ATTR(spoof_release, 0600, stealth_spoof_release_show, stealth_spoof_release_store);
static struct kobj_attribute stealth_status_attr =
	__ATTR(status, 0400, stealth_status_show, NULL);
static struct kobj_attribute stealth_reset_attr =
	__ATTR(reset, 0200, NULL, stealth_reset_store);

static struct attribute *stealth_attrs[] = {
	&stealth_mask_attr.attr,
	&stealth_spoof_release_attr.attr,
	&stealth_status_attr.attr,
	&stealth_reset_attr.attr,
	NULL,
};

static const struct attribute_group stealth_group = {
	.attrs = stealth_attrs,
};

int lipton_stealth_sysfs_init(struct kobject *parent)
{
	struct kobject *kobj;
	int ret;

	if (!parent)
		return -EINVAL;
	kobj = kobject_create_and_add("stealth", parent);
	if (!kobj)
		return -ENOMEM;
	ret = sysfs_create_group(kobj, &stealth_group);
	if (ret) {
		kobject_put(kobj);
		return ret;
	}
	pr_info("10-method Stealth Engine active (mask=0x%x)\n",
		(unsigned int)atomic_read(&stealth_mask));
	return 0;
}
