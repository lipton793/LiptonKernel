// SPDX-License-Identifier: GPL-2.0-only
/*
 * LiptonKernel public edition - Lipton Panic Engine kernel coordination node.
 *
 * Security boundary:
 *   Policy evaluation, trigger parsing (buttons, combos, NFC NDEF HMAC),
 *   owner authentication and reversible profile execution all reside in
 *   userspace (liblipton_helper.so / LiptonManager).
 *
 *   This file exposes only fixed-enum state tracking and audit counters under
 *   /sys/kernel/lipton/panic/.  It never accepts shell strings, arbitrary
 *   commands, paths, PINs, cryptographic keys or biometric data, and never
 *   performs destructive wipes or factory resets.
 */
#include <linux/atomic.h>
#include <linux/kobject.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/math64.h>
#include <linux/timekeeping.h>

#include "lipton_internal.h"

enum lipton_panic_event {
	LIPTON_PANIC_RESET = 0,
	LIPTON_PANIC_LOCK = 1,
	LIPTON_PANIC_PROTECT = 2,
	LIPTON_PANIC_SECURE_USB = 3,
	LIPTON_PANIC_SECURE_REBOOT = 4,
	LIPTON_PANIC_EVENT_MAX = 4,
};

static DEFINE_SPINLOCK(panic_state_lock);
static struct kobject *panic_kobj;
static bool panic_armed;
static u32 panic_last_level;
static u64 panic_last_ts_ms;
static atomic64_t panic_trigger_count = ATOMIC64_INIT(0);

static const char *panic_state_str_locked(void)
{
	if (panic_last_level > 0)
		return "triggered";
	return panic_armed ? "armed" : "disarmed";
}

static ssize_t available_show(struct kobject *kobj,
			      struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "1\n");
}

static ssize_t state_show(struct kobject *kobj,
			  struct kobj_attribute *attr, char *buf)
{
	const char *s;
	unsigned long flags;

	spin_lock_irqsave(&panic_state_lock, flags);
	s = panic_state_str_locked();
	spin_unlock_irqrestore(&panic_state_lock, flags);
	return sysfs_emit(buf, "%s\n", s);
}

static ssize_t armed_show(struct kobject *kobj,
			  struct kobj_attribute *attr, char *buf)
{
	bool armed;
	unsigned long flags;

	spin_lock_irqsave(&panic_state_lock, flags);
	armed = panic_armed;
	spin_unlock_irqrestore(&panic_state_lock, flags);
	return sysfs_emit(buf, "%u\n", armed ? 1U : 0U);
}

static ssize_t armed_store(struct kobject *kobj,
			   struct kobj_attribute *attr,
			   const char *buf, size_t count)
{
	u32 val;
	unsigned long flags;
	int ret;

	ret = kstrtou32(buf, 10, &val);
	if (ret || val > 1)
		return -EINVAL;

	spin_lock_irqsave(&panic_state_lock, flags);
	panic_armed = (val == 1);
	if (!panic_armed)
		panic_last_level = 0;
	spin_unlock_irqrestore(&panic_state_lock, flags);

	kobject_uevent(kobj, KOBJ_CHANGE);
	return count;
}

static ssize_t last_level_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	u32 level;
	unsigned long flags;

	spin_lock_irqsave(&panic_state_lock, flags);
	level = panic_last_level;
	spin_unlock_irqrestore(&panic_state_lock, flags);
	return sysfs_emit(buf, "%u\n", level);
}

static ssize_t last_ts_ms_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	u64 ts;
	unsigned long flags;

	spin_lock_irqsave(&panic_state_lock, flags);
	ts = panic_last_ts_ms;
	spin_unlock_irqrestore(&panic_state_lock, flags);
	return sysfs_emit(buf, "%llu\n", ts);
}

static ssize_t trigger_count_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%lld\n",
			  (long long)atomic64_read(&panic_trigger_count));
}

static ssize_t event_store(struct kobject *kobj,
			   struct kobj_attribute *attr,
			   const char *buf, size_t count)
{
	u32 ev;
	unsigned long flags;
	int ret;

	ret = kstrtou32(buf, 10, &ev);
	if (ret || ev > LIPTON_PANIC_EVENT_MAX)
		return -EINVAL;

	spin_lock_irqsave(&panic_state_lock, flags);
	if (ev == LIPTON_PANIC_RESET) {
		panic_last_level = 0;
	} else {
		panic_last_level = ev;
		panic_last_ts_ms = div_u64(ktime_get_boottime_ns(), NSEC_PER_MSEC);
		atomic64_inc(&panic_trigger_count);
	}
	spin_unlock_irqrestore(&panic_state_lock, flags);

	if (ev != LIPTON_PANIC_RESET)
		pr_info("lipton_panic: event level=%u acknowledged\n", ev);

	kobject_uevent(kobj, KOBJ_CHANGE);
	return count;
}

static struct kobj_attribute panic_available_attr = __ATTR_RO(available);
static struct kobj_attribute panic_state_attr = __ATTR_RO(state);
static struct kobj_attribute panic_armed_attr =
	__ATTR(armed, 0600, armed_show, armed_store);
static struct kobj_attribute panic_last_level_attr = __ATTR_RO(last_level);
static struct kobj_attribute panic_last_ts_ms_attr = __ATTR_RO(last_ts_ms);
static struct kobj_attribute panic_trigger_count_attr =
	__ATTR_RO(trigger_count);
static struct kobj_attribute panic_event_attr =
	__ATTR(event, 0200, NULL, event_store);

static struct attribute *lipton_panic_attrs[] = {
	&panic_available_attr.attr,
	&panic_state_attr.attr,
	&panic_armed_attr.attr,
	&panic_last_level_attr.attr,
	&panic_last_ts_ms_attr.attr,
	&panic_trigger_count_attr.attr,
	&panic_event_attr.attr,
	NULL,
};

static const struct attribute_group lipton_panic_group = {
	.attrs = lipton_panic_attrs,
};

int lipton_panic_init(void)
{
	struct kobject *root = lipton_root_kobject();
	int ret;

	if (!root)
		return -ENODEV;
	panic_kobj = kobject_create_and_add("panic", root);
	if (!panic_kobj)
		return -ENOMEM;
	ret = sysfs_create_group(panic_kobj, &lipton_panic_group);
	if (ret) {
		kobject_put(panic_kobj);
		panic_kobj = NULL;
		return ret;
	}
	return 0;
}
