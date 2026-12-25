// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lipton Dynamic KMI (DKMI) — BTF-Guarded Adaptive Module Loader & Telemetry
 *
 * Works in tandem with the on-device Lipton KABI/BTF verifier in AnyKernel3:
 *  - Tier 1 (lipton.kmi_mode=strict, default): enforces exact MODVERSIONS CRCs.
 *  - Tier 2 (lipton.kmi_mode=adaptive): activated only after on-device BTF
 *    structural verification proves 0 ABI-critical struct offset shifts and
 *    0 unresolved symbols against the target slot's kernel & module graph.
 *    Always enforces strict module_layout safety while adapting transitive
 *    genksyms CRC drift and recording full diagnostics in /sys/kernel/lipton/kmi.
 */

#define pr_fmt(fmt) "lipton_kmi: " fmt

#include <linux/atomic.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kobject.h>
#include <linux/lipton_kmi.h>
#include <linux/module.h>
#include <linux/panic.h>
#include <linux/printk.h>
#include <linux/ratelimit.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/sysfs.h>

#define LIPTON_KMI_VERSION	"1.0"
#define LIPTON_KMI_RING_SIZE	64
#define LIPTON_KMI_MOD_LEN	56

struct lipton_kmi_event {
	u64 seq;
	char mod[LIPTON_KMI_MOD_LEN];
	char sym[LIPTON_KMI_SYM_LEN];
	u32 exact_syms;
	u32 adapted_syms;
	u32 rejected_syms;
	u32 mod_crc;
	u32 kern_crc;
	int err;
	bool modlayout_bad;
};

static bool kmi_adaptive_mode __ro_after_init;
static char kmi_profile_name[32] __ro_after_init = "default";
static char kmi_contract_sig[24] __ro_after_init = "0x0";
static u32 kmi_allowed_modlayout __ro_after_init;
static bool kmi_has_allowed_modlayout __ro_after_init;

static atomic64_t stat_loaded_modules = ATOMIC64_INIT(0);
static atomic64_t stat_exact_modules = ATOMIC64_INIT(0);
static atomic64_t stat_adapted_modules = ATOMIC64_INIT(0);
static atomic64_t stat_rejected_modules = ATOMIC64_INIT(0);
static atomic64_t stat_exact_symbols = ATOMIC64_INIT(0);
static atomic64_t stat_adapted_symbols = ATOMIC64_INIT(0);
static atomic64_t stat_rejected_symbols = ATOMIC64_INIT(0);
static atomic64_t stat_modlayout_rejects = ATOMIC64_INIT(0);

static DEFINE_SPINLOCK(kmi_ring_lock);
static struct lipton_kmi_event kmi_ring[LIPTON_KMI_RING_SIZE];
static u64 kmi_ring_seq;

static char last_mm_mod[LIPTON_KMI_MOD_LEN];
static char last_mm_sym[LIPTON_KMI_SYM_LEN];
static u32 last_mm_mod_crc;
static u32 last_mm_kern_crc;
static bool last_mm_adapted;
static bool last_mm_valid;

static struct kobject *kmi_kobj;
static bool kmi_sysfs_ready;

static int __init lipton_kmi_mode_setup(char *str)
{
	if (!str)
		return 0;
	if (!strcmp(str, "adaptive") || !strcmp(str, "btf") || !strcmp(str, "1"))
		kmi_adaptive_mode = true;
	else if (!strcmp(str, "strict") || !strcmp(str, "0"))
		kmi_adaptive_mode = false;
	return 1;
}
__setup("lipton.kmi_mode=", lipton_kmi_mode_setup);

static int __init lipton_kmi_profile_setup(char *str)
{
	if (str && *str)
		strscpy(kmi_profile_name, str, sizeof(kmi_profile_name));
	return 1;
}
__setup("lipton.kmi_profile=", lipton_kmi_profile_setup);

static int __init lipton_kmi_sig_setup(char *str)
{
	if (str && *str)
		strscpy(kmi_contract_sig, str, sizeof(kmi_contract_sig));
	return 1;
}
__setup("lipton.kmi_sig=", lipton_kmi_sig_setup);

static int __init lipton_kmi_modlayout_setup(char *str)
{
	u32 val;
	if (str && !kstrtou32(str, 0, &val) && val != 0) {
		kmi_allowed_modlayout = val;
		kmi_has_allowed_modlayout = true;
	}
	return 1;
}
__setup("lipton.kmi_modlayout=", lipton_kmi_modlayout_setup);

bool lipton_kmi_adaptive_enabled(void)
{
	return READ_ONCE(kmi_adaptive_mode);
}

void lipton_kmi_note_exact(struct lipton_kmi_load_ctx *ctx)
{
	if (ctx)
		ctx->exact_syms++;
	atomic64_inc(&stat_exact_symbols);
}

int lipton_kmi_on_mismatch(struct lipton_kmi_load_ctx *ctx,
			   const char *modname, const char *symname,
			   u32 mod_crc, u32 kern_crc, bool is_modlayout)
{
	unsigned long flags;
	bool allow = is_modlayout ?
		(lipton_kmi_adaptive_enabled() &&
		 READ_ONCE(kmi_has_allowed_modlayout) &&
		 mod_crc == READ_ONCE(kmi_allowed_modlayout)) :
		lipton_kmi_adaptive_enabled();

	if (ctx) {
		if (!ctx->first_sym[0] && symname) {
			strscpy(ctx->first_sym, symname, sizeof(ctx->first_sym));
			ctx->first_mod_crc = mod_crc;
			ctx->first_kern_crc = kern_crc;
		}
		if (is_modlayout && !allow)
			ctx->modlayout_bad = true;
		if (allow)
			ctx->adapted_syms++;
		else
			ctx->rejected_syms++;
	}

	if (is_modlayout && !allow)
		atomic64_inc(&stat_modlayout_rejects);

	if (allow)
		atomic64_inc(&stat_adapted_symbols);
	else
		atomic64_inc(&stat_rejected_symbols);

	spin_lock_irqsave(&kmi_ring_lock, flags);
	strscpy(last_mm_mod, modname ? modname : "(unknown)", sizeof(last_mm_mod));
	strscpy(last_mm_sym, symname ? symname : "(unknown)", sizeof(last_mm_sym));
	last_mm_mod_crc = mod_crc;
	last_mm_kern_crc = kern_crc;
	last_mm_adapted = allow;
	last_mm_valid = true;
	spin_unlock_irqrestore(&kmi_ring_lock, flags);

	return allow ? 1 : 0;
}

void lipton_kmi_finish_module(const char *modname,
			      const struct lipton_kmi_load_ctx *ctx,
			      int load_err)
{
	unsigned long flags;
	struct lipton_kmi_event *ev;
	u64 seq;
	u32 exact = ctx ? ctx->exact_syms : 0;
	u32 adapted = ctx ? ctx->adapted_syms : 0;
	u32 rejected = ctx ? ctx->rejected_syms : 0;

	if (!load_err) {
		atomic64_inc(&stat_loaded_modules);
		if (adapted > 0) {
			atomic64_inc(&stat_adapted_modules);
			add_taint(TAINT_CRAP, LOCKDEP_STILL_OK);
			pr_info_ratelimited("adapted %s (%u/%u drifted CRCs, sample=%s mod=0x%08x kern=0x%08x)\n",
					    modname ? modname : "(unknown)",
					    adapted, exact + adapted,
					    (ctx && ctx->first_sym[0]) ? ctx->first_sym : "-",
					    ctx ? ctx->first_mod_crc : 0,
					    ctx ? ctx->first_kern_crc : 0);
		} else {
			atomic64_inc(&stat_exact_modules);
		}
	} else {
		atomic64_inc(&stat_rejected_modules);
	}

	if (adapted > 0 || rejected > 0 || load_err != 0) {
		spin_lock_irqsave(&kmi_ring_lock, flags);
		seq = ++kmi_ring_seq;
		ev = &kmi_ring[(seq - 1) % LIPTON_KMI_RING_SIZE];
		ev->seq = seq;
		strscpy(ev->mod, modname ? modname : "(unknown)", sizeof(ev->mod));
		strscpy(ev->sym,
			(ctx && ctx->first_sym[0]) ? ctx->first_sym : "-",
			sizeof(ev->sym));
		ev->exact_syms = exact;
		ev->adapted_syms = adapted;
		ev->rejected_syms = rejected;
		ev->mod_crc = ctx ? ctx->first_mod_crc : 0;
		ev->kern_crc = ctx ? ctx->first_kern_crc : 0;
		ev->err = load_err;
		ev->modlayout_bad = ctx ? ctx->modlayout_bad : false;
		spin_unlock_irqrestore(&kmi_ring_lock, flags);
	}
}

static ssize_t version_show(struct kobject *kobj,
			    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", LIPTON_KMI_VERSION);
}

static ssize_t mode_show(struct kobject *kobj,
			 struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n",
			  lipton_kmi_adaptive_enabled() ? "adaptive" : "strict");
}

static ssize_t profile_show(struct kobject *kobj,
			    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", kmi_profile_name);
}

static ssize_t contract_sig_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", kmi_contract_sig);
}

static ssize_t modlayout_crc_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "0x%08x\n", kmi_allowed_modlayout);
}

static ssize_t shims_show(struct kobject *kobj,
			  struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf,
			  "make_kuid make_kgid from_kuid from_kgid from_kuid_munged from_kgid_munged cpu_boost_kick\n");
}

static ssize_t stats_show(struct kobject *kobj,
			  struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf,
			  "loaded_modules=%lld\n"
			  "exact_crc_modules=%lld\n"
			  "adapted_crc_modules=%lld\n"
			  "rejected_modules=%lld\n"
			  "exact_symbols=%lld\n"
			  "adapted_symbols=%lld\n"
			  "rejected_symbols=%lld\n"
			  "modlayout_rejects=%lld\n",
			  (long long)atomic64_read(&stat_loaded_modules),
			  (long long)atomic64_read(&stat_exact_modules),
			  (long long)atomic64_read(&stat_adapted_modules),
			  (long long)atomic64_read(&stat_rejected_modules),
			  (long long)atomic64_read(&stat_exact_symbols),
			  (long long)atomic64_read(&stat_adapted_symbols),
			  (long long)atomic64_read(&stat_rejected_symbols),
			  (long long)atomic64_read(&stat_modlayout_rejects));
}

static ssize_t last_mismatch_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	unsigned long flags;
	char mod[LIPTON_KMI_MOD_LEN];
	char sym[LIPTON_KMI_SYM_LEN];
	u32 mcrc, kcrc;
	bool adapted, valid;

	spin_lock_irqsave(&kmi_ring_lock, flags);
	valid = last_mm_valid;
	if (valid) {
		strscpy(mod, last_mm_mod, sizeof(mod));
		strscpy(sym, last_mm_sym, sizeof(sym));
		mcrc = last_mm_mod_crc;
		kcrc = last_mm_kern_crc;
		adapted = last_mm_adapted;
	}
	spin_unlock_irqrestore(&kmi_ring_lock, flags);

	if (!valid)
		return sysfs_emit(buf, "none\n");

	return sysfs_emit(buf, "%s %s module_crc=0x%08x kernel_crc=0x%08x action=%s\n",
			  mod, sym, mcrc, kcrc, adapted ? "adapted" : "rejected");
}

static ssize_t events_show(struct kobject *kobj,
			   struct kobj_attribute *attr, char *buf)
{
	unsigned long flags;
	struct lipton_kmi_event snap[LIPTON_KMI_RING_SIZE];
	u64 total, start, i;
	unsigned int count = 0;
	int off = 0;

	spin_lock_irqsave(&kmi_ring_lock, flags);
	total = kmi_ring_seq;
	if (total > 0) {
		start = (total > LIPTON_KMI_RING_SIZE) ?
			(total - LIPTON_KMI_RING_SIZE + 1) : 1;
		for (i = start; i <= total; i++)
			snap[count++] = kmi_ring[(i - 1) % LIPTON_KMI_RING_SIZE];
	}
	spin_unlock_irqrestore(&kmi_ring_lock, flags);

	if (!count)
		return sysfs_emit(buf, "empty\n");

	for (i = 0; i < count; i++) {
		const struct lipton_kmi_event *e = &snap[i];
		const char *status = e->err ? "rejected" :
				     (e->adapted_syms ? "adapted" : "ok");

		off += scnprintf(buf + off, PAGE_SIZE - off,
				 "seq=%llu mod=%s status=%s exact=%u adapted=%u rejected=%u modlayout_bad=%u sample=%s(0x%08x->0x%08x) err=%d\n",
				 e->seq, e->mod, status, e->exact_syms,
				 e->adapted_syms, e->rejected_syms,
				 e->modlayout_bad ? 1U : 0U,
				 e->sym, e->mod_crc, e->kern_crc, e->err);
		if (off >= PAGE_SIZE - 128)
			break;
	}
	return off;
}

static struct kobj_attribute kmi_version_attr = __ATTR_RO(version);
static struct kobj_attribute kmi_mode_attr = __ATTR_RO(mode);
static struct kobj_attribute kmi_profile_attr = __ATTR_RO(profile);
static struct kobj_attribute kmi_contract_sig_attr = __ATTR_RO(contract_sig);
static struct kobj_attribute kmi_modlayout_crc_attr = __ATTR_RO(modlayout_crc);
static struct kobj_attribute kmi_shims_attr = __ATTR_RO(shims);
static struct kobj_attribute kmi_stats_attr = __ATTR_RO(stats);
static struct kobj_attribute kmi_last_mismatch_attr = __ATTR_RO(last_mismatch);
static struct kobj_attribute kmi_events_attr = __ATTR_RO(events);

static struct attribute *lipton_kmi_attrs[] = {
	&kmi_version_attr.attr,
	&kmi_mode_attr.attr,
	&kmi_profile_attr.attr,
	&kmi_contract_sig_attr.attr,
	&kmi_modlayout_crc_attr.attr,
	&kmi_shims_attr.attr,
	&kmi_stats_attr.attr,
	&kmi_last_mismatch_attr.attr,
	&kmi_events_attr.attr,
	NULL,
};

static const struct attribute_group lipton_kmi_group = {
	.attrs = lipton_kmi_attrs,
};

int lipton_kmi_sysfs_init(struct kobject *parent)
{
	int ret;

	if (kmi_sysfs_ready)
		return 0;
	if (!parent)
		return -EINVAL;

	kmi_kobj = kobject_create_and_add("kmi", parent);
	if (!kmi_kobj)
		return -ENOMEM;

	ret = sysfs_create_group(kmi_kobj, &lipton_kmi_group);
	if (ret) {
		kobject_put(kmi_kobj);
		kmi_kobj = NULL;
		return ret;
	}
	kmi_sysfs_ready = true;
	pr_info("Dynamic KMI v%s active (mode=%s, profile=%s, sig=%s)\n",
		LIPTON_KMI_VERSION,
		lipton_kmi_adaptive_enabled() ? "adaptive" : "strict",
		kmi_profile_name, kmi_contract_sig);
	return 0;
}

#ifndef CONFIG_LIPTON_PUBLIC
static struct kobject *lipton_fallback_root;

static int __init lipton_kmi_standalone_init(void)
{
	if (kmi_sysfs_ready)
		return 0;
	lipton_fallback_root = kobject_create_and_add("lipton", kernel_kobj);
	if (!lipton_fallback_root)
		return -ENOMEM;
	return lipton_kmi_sysfs_init(lipton_fallback_root);
}
late_initcall(lipton_kmi_standalone_init);
#endif
