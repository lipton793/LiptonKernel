#include <linux/lipton_kmi.h>
#include <linux/lipton_stealth.h>
// SPDX-License-Identifier: GPL-2.0-only
/*
 * LiptonKernel public edition - policy coordination core.
 *
 * One bounded monitor thread samples already-accounted PSI events, resolves
 * Android cgroup groups (including hybrid v1 cpu/blkio + v2 memory layouts),
 * and invokes each subsystem in a fixed priority order.  Platform-owned tunables are never overwritten blindly: every
 * subsystem reads back the current value, saves it before its own bounded
 * intervention, and only restores when the value is still the one it wrote.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/init.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/sched.h>
#include <linux/wait.h>
#include <linux/mutex.h>
#include <linux/jiffies.h>
#include <linux/atomic.h>
#include <linux/cgroup.h>
#include <linux/psi.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/string.h>
#include <linux/utsname.h>
#include <linux/lipton_kernel.h>

#include "lipton_internal.h"

extern struct cgroup_subsys cpu_cgrp_subsys;
extern struct cgroup_subsys io_cgrp_subsys;

DEFINE_MUTEX(lipton_core_lock);

struct lipton_feature lipton_fg_feature = {
	.name = "frameguard",
	.reason = "disabled",
};
struct lipton_feature lipton_cont_feature = {
	.name = "continuity",
	.reason = "disabled",
};
struct lipton_feature lipton_sustain_feature = {
	.name = "sustain",
	.reason = "disabled",
};
struct lipton_feature lipton_storage_feature = {
	.name = "storage",
	.reason = "disabled",
};
struct lipton_feature lipton_predict_feature = {
	.name = "predict",
	.reason = "disabled",
};

struct lipton_psi_snapshot lipton_psi;

static struct kobject *lipton_root;
static struct task_struct *lipton_thread;
static DECLARE_WAIT_QUEUE_HEAD(lipton_core_wq);
static DECLARE_WAIT_QUEUE_HEAD(lipton_sync_wq);
static atomic64_t lipton_sync_requested = ATOMIC64_INIT(0);
static atomic64_t lipton_sync_done = ATOMIC64_INIT(0);

static struct psi_trigger *psi_cpu_some;
static struct psi_trigger *psi_mem_some;
static struct psi_trigger *psi_mem_full;
static struct psi_trigger *psi_io_some;
static unsigned long last_cpu_event;
static unsigned long last_mem_event;
static unsigned long last_mem_full_event;
static unsigned long last_io_event;

struct lipton_cg_slot {
	struct cgroup *cgrp;
	unsigned long retry_at;
	bool populated;
};

static struct lipton_cg_slot cg_slots[LIPTON_CG_ROLES];
static const char *const cg_paths[LIPTON_CG_ROLES] = {
	[LIPTON_CG_TOP_APP] = "top-app",
	[LIPTON_CG_FOREGROUND] = "foreground",
	[LIPTON_CG_BACKGROUND] = "background",
};

struct kobject *lipton_root_kobject(void)
{
	return lipton_root;
}

const char *lipton_state_name(enum lipton_state state)
{
	switch (state) {
	case LIPTON_DISABLED:
		return "disabled";
	case LIPTON_WAITING:
		return "waiting";
	case LIPTON_ACTIVE:
		return "active";
	case LIPTON_LIMITED:
		return "limited";
	case LIPTON_UNAVAILABLE:
		return "unavailable";
	case LIPTON_ERROR:
		return "error";
	default:
		return "unknown";
	}
}

void lipton_feature_set(struct lipton_feature *f, enum lipton_state state,
			const char *reason, int err)
{
	f->state = state;
	f->reason = reason;
	f->err = err;
	f->updated = jiffies;
}

static bool sync_pending(void)
{
	return atomic64_read(&lipton_sync_requested) !=
	       atomic64_read(&lipton_sync_done);
}

void lipton_core_sync(void)
{
	u64 target;

	if (!lipton_thread || current == lipton_thread)
		return;

	target = atomic64_inc_return(&lipton_sync_requested);
	wake_up_interruptible_all(&lipton_core_wq);
	wait_event_timeout(lipton_sync_wq,
			   atomic64_read(&lipton_sync_done) >= target,
			   3 * HZ);
}

struct cgroup *lipton_cgroup_peek_locked(enum lipton_cg_role role)
{
	if (role < 0 || role >= LIPTON_CG_ROLES)
		return NULL;
	return cg_slots[role].cgrp;
}

static bool feature_needs_tick(const struct lipton_feature *f)
{
	return READ_ONCE(f->state) == LIPTON_ERROR;
}

static bool any_enabled_lockless(void)
{
	return READ_ONCE(lipton_fg_feature.enabled) ||
	       READ_ONCE(lipton_cont_feature.enabled) ||
	       READ_ONCE(lipton_sustain_feature.enabled) ||
	       READ_ONCE(lipton_storage_feature.enabled) ||
	       READ_ONCE(lipton_predict_feature.enabled) ||
	       feature_needs_tick(&lipton_fg_feature) ||
	       feature_needs_tick(&lipton_cont_feature) ||
	       feature_needs_tick(&lipton_sustain_feature) ||
	       feature_needs_tick(&lipton_storage_feature);
}

static bool any_enabled_locked(void)
{
	return lipton_fg_feature.enabled || lipton_cont_feature.enabled ||
	       lipton_sustain_feature.enabled ||
	       lipton_storage_feature.enabled ||
	       lipton_predict_feature.enabled ||
	       lipton_fg_feature.state == LIPTON_ERROR ||
	       lipton_cont_feature.state == LIPTON_ERROR ||
	       lipton_sustain_feature.state == LIPTON_ERROR ||
	       lipton_storage_feature.state == LIPTON_ERROR;
}

/* -------------------- Android cgroup resolution ------------------------- */

struct cgroup *lipton_cgroup_get_locked(enum lipton_cg_role role)
{
	struct lipton_cg_slot *slot;
	struct cgroup *cgrp;
	struct cgroup_subsys *ss;

	if (role < 0 || role >= LIPTON_CG_ROLES)
		return NULL;
	slot = &cg_slots[role];
	if (slot->cgrp)
		return slot->cgrp;
	if (slot->retry_at && time_before(jiffies, slot->retry_at))
		return NULL;

	/* CPU names live on the cpu hierarchy; background lives on blkio. */
	ss = role == LIPTON_CG_BACKGROUND ? &io_cgrp_subsys :
					    &cpu_cgrp_subsys;
	cgrp = lipton_cgroup_get_child(ss, cg_paths[role]);
	if (IS_ERR_OR_NULL(cgrp)) {
		slot->retry_at = jiffies + 2 * HZ;
		return NULL;
	}
	slot->cgrp = cgrp;
	slot->retry_at = 0;
	return cgrp;
}

bool lipton_cgroup_populated_locked(enum lipton_cg_role role)
{
	if (role < 0 || role >= LIPTON_CG_ROLES)
		return false;
	return cg_slots[role].populated;
}

bool lipton_interactive_populated_locked(void)
{
	return lipton_cgroup_populated_locked(LIPTON_CG_TOP_APP) ||
	       lipton_cgroup_populated_locked(LIPTON_CG_FOREGROUND);
}

static void refresh_cgroups_locked(void)
{
	int i;

	for (i = 0; i < LIPTON_CG_ROLES; i++) {
		struct cgroup *cgrp = lipton_cgroup_get_locked(i);

		cg_slots[i].populated = cgrp && lipton_cgroup_has_tasks(cgrp);
	}
}

/* ------------------------------ PSI input ------------------------------- */

static void release_one_trigger(struct psi_trigger **trigger)
{
	if (*trigger) {
		psi_trigger_destroy(*trigger);
		*trigger = NULL;
	}
}

static void psi_release_locked(void)
{
	release_one_trigger(&psi_cpu_some);
	release_one_trigger(&psi_mem_some);
	release_one_trigger(&psi_mem_full);
	release_one_trigger(&psi_io_some);
	lipton_psi.available = false;
	lipton_psi.cpu = false;
	lipton_psi.mem = false;
	lipton_psi.mem_full = false;
	lipton_psi.io = false;
}

static int psi_create_one(struct psi_trigger **trigger, const char *spec,
			  enum psi_res res)
{
	char buf[32];
	struct psi_trigger *t;

	strscpy(buf, spec, sizeof(buf));
	t = psi_trigger_create(&psi_system, buf, res, NULL, NULL);
	if (IS_ERR(t))
		return PTR_ERR(t);
	*trigger = t;
	return 0;
}

static int psi_ensure_locked(void)
{
	int ret;

	if (psi_cpu_some && psi_mem_some && psi_mem_full && psi_io_some) {
		lipton_psi.available = true;
		return 0;
	}
	psi_release_locked();
	/* Sensitive thresholds only wake the coordinator; hysteresis is below. */
	ret = psi_create_one(&psi_cpu_some, "some 20000 250000", PSI_CPU);
	if (ret)
		goto fail;
	ret = psi_create_one(&psi_mem_some, "some 15000 500000", PSI_MEM);
	if (ret)
		goto fail;
	ret = psi_create_one(&psi_mem_full, "full 5000 500000", PSI_MEM);
	if (ret)
		goto fail;
	ret = psi_create_one(&psi_io_some, "some 25000 500000", PSI_IO);
	if (ret)
		goto fail;
	lipton_psi.available = true;
	return 0;
fail:
	psi_release_locked();
	lipton_psi.available = false;
	return ret;
}

static bool take_event(struct psi_trigger *trigger, unsigned long *stamp,
		       u64 *counter)
{
	if (!trigger || !trigger->event)
		return false;
	if (cmpxchg(&trigger->event, 1, 0) == 1) {
		*stamp = jiffies;
		(*counter)++;
		return true;
	}
	return false;
}

static bool recent(unsigned long now, unsigned long stamp, unsigned int ms)
{
	return stamp && time_before(now, stamp + msecs_to_jiffies(ms));
}

static void sample_psi_locked(void)
{
	unsigned long now = jiffies;

	if (!lipton_psi.available) {
		lipton_psi.cpu = false;
		lipton_psi.mem = false;
		lipton_psi.mem_full = false;
		lipton_psi.io = false;
		return;
	}
	take_event(psi_cpu_some, &last_cpu_event, &lipton_psi.cpu_events);
	take_event(psi_mem_some, &last_mem_event, &lipton_psi.mem_events);
	take_event(psi_mem_full, &last_mem_full_event,
		   &lipton_psi.mem_full_events);
	take_event(psi_io_some, &last_io_event, &lipton_psi.io_events);

	/* Linger windows are 3-4 trigger periods, providing hysteresis. */
	lipton_psi.cpu = recent(now, last_cpu_event, 750);
	lipton_psi.mem = recent(now, last_mem_event, 1600);
	lipton_psi.mem_full = recent(now, last_mem_full_event, 1600);
	lipton_psi.io = recent(now, last_io_event, 1200);
}

/* -------------------------- coordination pass --------------------------- */

static void core_tick_locked(bool any)
{
	bool sustain_active = false;

	if (any) {
		if (psi_ensure_locked())
			lipton_psi.available = false;
		sample_psi_locked();
	}
	refresh_cgroups_locked();

	/* Sustain is first: its stock-frequency cap constrains FrameGuard. */
	sustain_active = lipton_sustain_tick();
	lipton_frameguard_tick(sustain_active);
	lipton_continuity_tick();
	lipton_storage_tick();
	lipton_predict_tick(sustain_active);

	if (!any_enabled_locked())
		psi_release_locked();
}

static int lipton_core_thread(void *unused)
{
	while (!kthread_should_stop()) {
		bool any, pending;

		any = any_enabled_lockless();
		pending = sync_pending();
		if (!any && !pending) {
			wait_event_interruptible_timeout(lipton_core_wq,
				kthread_should_stop() ||
				any_enabled_lockless() || sync_pending(),
				HZ);
			if (kthread_should_stop())
				break;
			any = any_enabled_lockless();
			pending = sync_pending();
			if (!any && !pending)
				continue;
		}
		if (any && !sync_pending()) {
			wait_event_interruptible_timeout(lipton_core_wq,
				kthread_should_stop() || sync_pending(),
				msecs_to_jiffies(200));
			if (kthread_should_stop())
				break;
		}

		mutex_lock(&lipton_core_lock);
		any = any_enabled_locked();
		pending = sync_pending();
		if (any || pending)
			core_tick_locked(any);
		atomic64_set(&lipton_sync_done,
			     atomic64_read(&lipton_sync_requested));
		wake_up_all(&lipton_sync_wq);
		mutex_unlock(&lipton_core_lock);
	}
	return 0;
}

/* ------------------------------ sysfs root ------------------------------ */

static unsigned int capabilities_mask(void)
{
	unsigned int cap = 0;

	if (IS_ENABLED(CONFIG_LIPTON_FRAMEGUARD))
		cap |= LIPTON_CAP_FRAMEGUARD;
	if (IS_ENABLED(CONFIG_LIPTON_APP_CONTINUITY))
		cap |= LIPTON_CAP_CONTINUITY;
	if (IS_ENABLED(CONFIG_LIPTON_PREDICTIVE_LAUNCH))
		cap |= LIPTON_CAP_PREDICT;
	if (IS_ENABLED(CONFIG_LIPTON_SUSTAIN))
		cap |= LIPTON_CAP_SUSTAIN;
	if (IS_ENABLED(CONFIG_LIPTON_STORAGE_SHIELD))
		cap |= LIPTON_CAP_STORAGE;
	if (IS_ENABLED(CONFIG_LIPTON_USB_IMAGEDRIVE))
		cap |= LIPTON_CAP_IMAGEDRIVE;
	if (IS_ENABLED(CONFIG_LIPTON_PANIC))
		cap |= LIPTON_CAP_PANIC;
	cap |= LIPTON_CAP_STEALTH | LIPTON_CAP_DIRECT_IPC;
	return cap;
}

static ssize_t protocol_version_show(struct kobject *kobj,
				     struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", LIPTON_PROTOCOL_VERSION);
}

static ssize_t kernel_release_show(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", utsname()->release);
}

static ssize_t capabilities_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "0x%x\n", capabilities_mask());
}

static void status_feature_line(char *buf, int *off, ssize_t size,
				const struct lipton_feature *f)
{
	*off += scnprintf(buf + *off, size - *off,
			  "feature.%s.enabled=%u\n"
			  "feature.%s.state=%s\n"
			  "feature.%s.reason=%s\n"
			  "feature.%s.error=%d\n",
			  f->name, f->enabled ? 1U : 0U,
			  f->name, lipton_state_name(f->state),
			  f->name, f->reason ? f->reason : "unknown",
			  f->name, f->err);
}

static ssize_t status_show(struct kobject *kobj,
			   struct kobj_attribute *attr, char *buf)
{
	const struct lipton_feature *features[] = {
		&lipton_fg_feature, &lipton_cont_feature,
		&lipton_predict_feature, &lipton_sustain_feature,
		&lipton_storage_feature,
	};
	ssize_t size = PAGE_SIZE;
	int off = 0, i;

	mutex_lock(&lipton_core_lock);
	off += scnprintf(buf + off, size - off,
			 "protocol=%u\n"
			 "capabilities=0x%x\n"
			 "psi.available=%u\n"
			 "psi.cpu=%u\n"
			 "psi.mem=%u\n"
			 "psi.mem_full=%u\n"
			 "psi.io=%u\n"
			 "psi.cpu_events=%llu\n"
			 "psi.mem_events=%llu\n"
			 "psi.mem_full_events=%llu\n"
			 "psi.io_events=%llu\n",
			 LIPTON_PROTOCOL_VERSION, capabilities_mask(),
			 lipton_psi.available ? 1U : 0U,
			 lipton_psi.cpu ? 1U : 0U,
			 lipton_psi.mem ? 1U : 0U,
			 lipton_psi.mem_full ? 1U : 0U,
			 lipton_psi.io ? 1U : 0U,
			 lipton_psi.cpu_events, lipton_psi.mem_events,
			 lipton_psi.mem_full_events, lipton_psi.io_events);
	for (i = 0; i < ARRAY_SIZE(features); i++)
		status_feature_line(buf, &off, size, features[i]);
	for (i = 0; i < LIPTON_CG_ROLES; i++)
		off += scnprintf(buf + off, size - off,
				 "cgroup.%s.resolved=%u\n"
				 "cgroup.%s.populated=%u\n",
				 cg_paths[i],
				 cg_slots[i].cgrp ? 1U : 0U,
				 cg_paths[i],
				 cg_slots[i].populated ? 1U : 0U);
	mutex_unlock(&lipton_core_lock);
	return off;
}

#ifdef CONFIG_LIPTON_USB_IMAGEDRIVE
static ssize_t imagedrive_available_show(struct kobject *kobj,
					 struct kobj_attribute *attr,
					 char *buf)
{
	/* Compile-time availability only; hardware/ConfigFS is checked by app. */
	return sysfs_emit(buf, "1\n");
}

static ssize_t imagedrive_implementation_show(struct kobject *kobj,
					      struct kobj_attribute *attr,
					      char *buf)
{
	return sysfs_emit(buf, "configfs_mass_storage_userspace\n");
}

static atomic64_t lipton_usb_read_bytes = ATOMIC64_INIT(0);
static atomic64_t lipton_usb_write_bytes = ATOMIC64_INIT(0);
static atomic64_t lipton_usb_io_errors = ATOMIC64_INIT(0);
static atomic64_t lipton_usb_reset_count = ATOMIC64_INIT(0);

void lipton_usb_stat_read(u64 bytes)
{
	if (bytes)
		atomic64_add((s64)bytes, &lipton_usb_read_bytes);
}

void lipton_usb_stat_write(u64 bytes)
{
	if (bytes)
		atomic64_add((s64)bytes, &lipton_usb_write_bytes);
}

void lipton_usb_stat_error(void)
{
	atomic64_inc(&lipton_usb_io_errors);
}

void lipton_usb_stat_reset(void)
{
	atomic64_inc(&lipton_usb_reset_count);
}

static ssize_t io_read_bytes_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%lld\n",
			  (long long)atomic64_read(&lipton_usb_read_bytes));
}

static ssize_t io_write_bytes_show(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%lld\n",
			  (long long)atomic64_read(&lipton_usb_write_bytes));
}

static ssize_t io_errors_show(struct kobject *kobj,
			      struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%lld\n",
			  (long long)atomic64_read(&lipton_usb_io_errors));
}

static ssize_t usb_reset_count_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%lld\n",
			  (long long)atomic64_read(&lipton_usb_reset_count));
}

static ssize_t stats_reset_store(struct kobject *kobj,
				 struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	u32 val;

	if (kstrtou32(buf, 10, &val) || val != 1)
		return -EINVAL;
	atomic64_set(&lipton_usb_read_bytes, 0);
	atomic64_set(&lipton_usb_write_bytes, 0);
	atomic64_set(&lipton_usb_io_errors, 0);
	atomic64_set(&lipton_usb_reset_count, 0);
	return count;
}
#endif

static ssize_t reset_store(struct kobject *kobj, struct kobj_attribute *attr,
			   const char *buf, size_t count)
{
	u32 value;
	int ret;

	ret = kstrtou32(buf, 10, &value);
	if (ret || value != 1)
		return -EINVAL;

	if (IS_ENABLED(CONFIG_LIPTON_FRAMEGUARD)) {
		mutex_lock(&lipton_core_lock);
		lipton_frameguard_reset_config_locked();
		lipton_frameguard_restore_locked();
		lipton_fg_feature.enabled = false;
		lipton_feature_set(&lipton_fg_feature, LIPTON_DISABLED,
				   "reset", 0);
		mutex_unlock(&lipton_core_lock);
	}
	if (IS_ENABLED(CONFIG_LIPTON_APP_CONTINUITY)) {
		mutex_lock(&lipton_core_lock);
		lipton_continuity_reset_config_locked();
		lipton_continuity_restore_locked();
		lipton_cont_feature.enabled = false;
		lipton_feature_set(&lipton_cont_feature, LIPTON_DISABLED,
				   "reset", 0);
		mutex_unlock(&lipton_core_lock);
	}
	if (IS_ENABLED(CONFIG_LIPTON_PREDICTIVE_LAUNCH)) {
		mutex_lock(&lipton_core_lock);
		lipton_predict_reset_config_locked();
		lipton_predict_restore_locked();
		lipton_predict_feature.enabled = false;
		lipton_feature_set(&lipton_predict_feature, LIPTON_DISABLED,
				   "reset", 0);
		mutex_unlock(&lipton_core_lock);
	}
	if (IS_ENABLED(CONFIG_LIPTON_SUSTAIN)) {
		mutex_lock(&lipton_core_lock);
		lipton_sustain_reset_config_locked();
		lipton_sustain_restore_locked();
		lipton_sustain_feature.enabled = false;
		lipton_feature_set(&lipton_sustain_feature, LIPTON_DISABLED,
				   "reset", 0);
		mutex_unlock(&lipton_core_lock);
	}
	if (IS_ENABLED(CONFIG_LIPTON_STORAGE_SHIELD)) {
		mutex_lock(&lipton_core_lock);
		lipton_storage_reset_config_locked();
		lipton_storage_restore_locked();
		lipton_storage_feature.enabled = false;
		lipton_feature_set(&lipton_storage_feature, LIPTON_DISABLED,
				   "reset", 0);
		mutex_unlock(&lipton_core_lock);
	}
	lipton_core_sync();
	return count;
}

static struct kobj_attribute protocol_version_attr =
	__ATTR_RO(protocol_version);
static struct kobj_attribute kernel_release_attr = __ATTR_RO(kernel_release);
static struct kobj_attribute capabilities_attr = __ATTR_RO(capabilities);
static struct kobj_attribute status_attr = __ATTR_RO(status);
static struct kobj_attribute reset_attr = __ATTR(reset, 0200, NULL, reset_store);
#ifdef CONFIG_LIPTON_USB_IMAGEDRIVE
static struct kobj_attribute imagedrive_available_attr =
	__ATTR_RO(imagedrive_available);
static struct kobj_attribute imagedrive_implementation_attr =
	__ATTR_RO(imagedrive_implementation);
static struct kobj_attribute imagedrive_io_read_attr =
	__ATTR_RO(io_read_bytes);
static struct kobj_attribute imagedrive_io_write_attr =
	__ATTR_RO(io_write_bytes);
static struct kobj_attribute imagedrive_io_errors_attr =
	__ATTR_RO(io_errors);
static struct kobj_attribute imagedrive_usb_reset_attr =
	__ATTR_RO(usb_reset_count);
static struct kobj_attribute imagedrive_stats_reset_attr =
	__ATTR(stats_reset, 0200, NULL, stats_reset_store);
#endif

static struct attribute *lipton_root_attrs[] = {
	&protocol_version_attr.attr,
	&kernel_release_attr.attr,
	&capabilities_attr.attr,
	&status_attr.attr,
	&reset_attr.attr,
	NULL,
};

static const struct attribute_group lipton_root_group = {
	.attrs = lipton_root_attrs,
};

static int __init lipton_core_init(void)
{
	int ret = 0;

	lipton_root = kobject_create_and_add("lipton", kernel_kobj);
	if (!lipton_root)
		return -ENOMEM;
	ret = sysfs_create_group(lipton_root, &lipton_root_group);
	if (ret)
		goto err_root;
	lipton_kmi_sysfs_init(lipton_root);
	lipton_stealth_sysfs_init(lipton_root);

#ifdef CONFIG_LIPTON_USB_IMAGEDRIVE
	{
		struct kobject *usb = kobject_create_and_add("imagedrive",
							     lipton_root);
		if (usb) {
			sysfs_create_file(usb, &imagedrive_available_attr.attr);
			sysfs_create_file(usb,
					  &imagedrive_implementation_attr.attr);
			sysfs_create_file(usb, &imagedrive_io_read_attr.attr);
			sysfs_create_file(usb, &imagedrive_io_write_attr.attr);
			sysfs_create_file(usb, &imagedrive_io_errors_attr.attr);
			sysfs_create_file(usb, &imagedrive_usb_reset_attr.attr);
			sysfs_create_file(usb, &imagedrive_stats_reset_attr.attr);
		}
	}
#endif

	if (IS_ENABLED(CONFIG_LIPTON_FRAMEGUARD)) {
		ret = lipton_frameguard_init();
		if (ret)
			goto err_root;
	}
	if (IS_ENABLED(CONFIG_LIPTON_APP_CONTINUITY)) {
		ret = lipton_continuity_init();
		if (ret)
			goto err_root;
	}
	if (IS_ENABLED(CONFIG_LIPTON_PREDICTIVE_LAUNCH)) {
		ret = lipton_predict_init();
		if (ret)
			goto err_root;
	}
	if (IS_ENABLED(CONFIG_LIPTON_SUSTAIN)) {
		ret = lipton_sustain_init();
		if (ret)
			goto err_root;
	}
	if (IS_ENABLED(CONFIG_LIPTON_STORAGE_SHIELD)) {
		ret = lipton_storage_init();
		if (ret)
			goto err_root;
	}
	if (IS_ENABLED(CONFIG_LIPTON_PANIC)) {
		ret = lipton_panic_init();
		if (ret)
			goto err_root;
	}

	lipton_thread = kthread_run(lipton_core_thread, NULL, "lipton-core");
	if (IS_ERR(lipton_thread)) {
		ret = PTR_ERR(lipton_thread);
		lipton_thread = NULL;
		goto err_root;
	}
	pr_info("lipton: public feature core protocol %u initialized\n",
		LIPTON_PROTOCOL_VERSION);
	return 0;

err_root:
	lipton_root = NULL;
	return ret;
}
late_initcall(lipton_core_init);
