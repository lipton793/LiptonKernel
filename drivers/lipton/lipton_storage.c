// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lipton Storage Shield - bounded background write throttling.
 *
 * Storage Shield is the only subsystem that changes block I/O policy.  It
 * tightens blk-throttle's standard per-cgroup/device io.max write bandwidth
 * for the background cgroup after interactive I/O pressure is observed on the
 * top-app/foreground cgroups.  Reads and platform-configured caps are kept;
 * fsync/flush semantics are untouched.  The previous limit is restored after
 * a bounded hold or whenever the platform takes ownership of the tunable.
 */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/string.h>

#include "lipton_internal.h"

#define STORAGE_DEFAULT_WRITE_CAP_MB 48
#define STORAGE_DEFAULT_HOLD_MS 1000

struct storage_config {
	u32 write_cap_mb;
	u32 hold_ms;
	u32 major;
	u32 minor;
};

struct storage_runtime {
	bool applied;
	struct cgroup *applied_cg;
	u32 applied_major;
	u32 applied_minor;
	struct lipton_io_limit old_limit;
	struct lipton_io_limit applied_limit;
	unsigned long hold_until;
	unsigned long cooldown_until;
	struct lipton_io_limit last_current;
	bool have_current;
};

static struct storage_config storage_cfg = {
	.write_cap_mb = STORAGE_DEFAULT_WRITE_CAP_MB,
	.hold_ms = STORAGE_DEFAULT_HOLD_MS,
};
static struct storage_runtime storage;

static bool storage_limit_equal(const struct lipton_io_limit *a,
				const struct lipton_io_limit *b)
{
	return a->rbps == b->rbps && a->wbps == b->wbps &&
	       a->riops == b->riops && a->wiops == b->wiops;
}

static u64 storage_cap_bytes(void)
{
	return (u64)storage_cfg.write_cap_mb << 20;
}

static void storage_clear_ownership(void)
{
	storage.applied = false;
	storage.applied_cg = NULL;
	storage.applied_major = 0;
	storage.applied_minor = 0;
	storage.hold_until = 0;
}

/* Restore the saved limit if and only if our value is still in place. */
static int storage_release_locked(void)
{
	struct lipton_io_limit cur, readback;
	int ret;

	if (!storage.applied)
		return 0;
	if (!storage.applied_cg) {
		storage_clear_ownership();
		return 0;
	}
	ret = lipton_cgroup_io_limit_get(storage.applied_cg,
					 storage.applied_major,
					 storage.applied_minor, &cur);
	if (ret == -ENOENT || ret == -ENODEV || ret == -EOPNOTSUPP) {
		storage_clear_ownership();
		return 0;
	}
	if (ret)
		return ret;
	storage.last_current = cur;
	storage.have_current = true;
	if (!storage_limit_equal(&cur, &storage.applied_limit)) {
		/* Platform changed io.max after us; never clobber it. */
		storage_clear_ownership();
		return 0;
	}
	ret = lipton_cgroup_io_limit_set(storage.applied_cg,
					 storage.applied_major,
					 storage.applied_minor,
					 &storage.old_limit, &readback);
	if (ret)
		return ret;
	if (!storage_limit_equal(&readback, &storage.old_limit))
		return -EIO;
	storage.last_current = readback;
	storage_clear_ownership();
	return 0;
}

void lipton_storage_restore_locked(void)
{
	storage_release_locked();
}

static const char *storage_state_reason(int ret)
{
	if (ret == -EOPNOTSUPP)
		return "io_controller_unavailable";
	if (ret == -ENODEV)
		return "device_unavailable";
	return "io_limit_error";
}

void lipton_storage_tick(void)
{
	struct lipton_feature *feature = &lipton_storage_feature;
	struct cgroup *bg;
	struct lipton_io_limit old, desired, readback, cur;
	unsigned long now = jiffies;
	u64 cap;
	bool trigger;
	int ret;

	if (!IS_ENABLED(CONFIG_LIPTON_STORAGE_SHIELD)) {
		storage_release_locked();
		lipton_feature_set(feature, LIPTON_UNAVAILABLE, "not_compiled", 0);
		return;
	}
	if (!feature->enabled) {
		ret = storage_release_locked();
		if (ret)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", ret);
		else
			lipton_feature_set(feature, LIPTON_DISABLED,
					   "disabled", 0);
		return;
	}
	if (!lipton_psi.available) {
		ret = storage_release_locked();
		if (ret)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", ret);
		else
			lipton_feature_set(feature, LIPTON_UNAVAILABLE,
					   "psi_unavailable", 0);
		return;
	}
	bg = lipton_cgroup_get_locked(LIPTON_CG_BACKGROUND);
	if (!bg) {
		storage_release_locked();
		lipton_feature_set(feature, LIPTON_UNAVAILABLE,
				   "missing_cgroup", 0);
		return;
	}
	if (!storage_cfg.major && !storage_cfg.minor) {
		ret = storage_release_locked();
		if (ret)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", ret);
		else
			lipton_feature_set(feature, LIPTON_UNAVAILABLE,
					   "no_device_configured", 0);
		return;
	}

	/* If the selected device/group changed, restore old ownership first. */
	if (storage.applied &&
	    (storage.applied_cg != bg ||
	     storage.applied_major != storage_cfg.major ||
	     storage.applied_minor != storage_cfg.minor)) {
		ret = storage_release_locked();
		if (ret) {
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", ret);
			return;
		}
	}

	trigger = lipton_interactive_populated_locked() &&
		  lipton_cgroup_populated_locked(LIPTON_CG_BACKGROUND) &&
		  lipton_psi.io;

	if (storage.applied) {
		ret = lipton_cgroup_io_limit_get(bg, storage.applied_major,
						 storage.applied_minor, &cur);
		if (ret) {
			if (ret == -ENODEV || ret == -EOPNOTSUPP) {
				storage_clear_ownership();
				lipton_feature_set(feature,
						   LIPTON_UNAVAILABLE,
						   storage_state_reason(ret),
						   ret);
				return;
			}
			lipton_feature_set(feature, LIPTON_ERROR,
					   "read_failed", ret);
			return;
		}
		storage.last_current = cur;
		storage.have_current = true;
		if (!storage_limit_equal(&cur, &storage.applied_limit)) {
			storage_clear_ownership();
			storage.cooldown_until = now + HZ;
			lipton_feature_set(feature, LIPTON_LIMITED,
					   "platform_changed", 0);
			return;
		}
		if (!lipton_cgroup_populated_locked(LIPTON_CG_BACKGROUND)) {
			ret = storage_release_locked();
			if (ret)
				lipton_feature_set(feature, LIPTON_ERROR,
						   "restore_failed", ret);
			else
				lipton_feature_set(feature, LIPTON_WAITING,
						   "no_background_tasks", 0);
			return;
		}
		if (trigger)
			storage.hold_until =
				now + msecs_to_jiffies(storage_cfg.hold_ms);
		if (!storage.hold_until ||
		    time_after_eq(now, storage.hold_until)) {
			ret = storage_release_locked();
			if (ret)
				lipton_feature_set(feature, LIPTON_ERROR,
						   "restore_failed", ret);
			else
				lipton_feature_set(feature, LIPTON_WAITING,
						   "hold_expired", 0);
			return;
		}
		lipton_feature_set(feature, LIPTON_ACTIVE,
				   "background_write_cap", 0);
		return;
	}

	if (!lipton_interactive_populated_locked()) {
		lipton_feature_set(feature, LIPTON_WAITING,
				   "no_interactive_tasks", 0);
		return;
	}
	if (!lipton_cgroup_populated_locked(LIPTON_CG_BACKGROUND)) {
		lipton_feature_set(feature, LIPTON_WAITING,
				   "no_background_tasks", 0);
		return;
	}
	if (!lipton_psi.io) {
		lipton_feature_set(feature, LIPTON_WAITING,
				   "no_io_contention", 0);
		return;
	}
	if (time_before(now, storage.cooldown_until)) {
		lipton_feature_set(feature, LIPTON_WAITING, "cooldown", 0);
		return;
	}

	ret = lipton_cgroup_io_limit_get(bg, storage_cfg.major,
					 storage_cfg.minor, &old);
	if (ret) {
		lipton_feature_set(feature,
				   (ret == -ENODEV || ret == -EOPNOTSUPP) ?
				   LIPTON_UNAVAILABLE : LIPTON_ERROR,
				   storage_state_reason(ret), ret);
		return;
	}
	storage.last_current = old;
	storage.have_current = true;
	cap = storage_cap_bytes();
	if (old.wbps && old.wbps <= cap) {
		lipton_feature_set(feature, LIPTON_LIMITED,
				   "platform_cap_stricter_or_equal", 0);
		return;
	}

	desired = old;
	desired.wbps = cap;
	ret = lipton_cgroup_io_limit_set(bg, storage_cfg.major,
					 storage_cfg.minor, &desired,
					 &readback);
	if (ret) {
		lipton_feature_set(feature,
				   (ret == -ENODEV || ret == -EOPNOTSUPP) ?
				   LIPTON_UNAVAILABLE : LIPTON_ERROR,
				   ret == -EIO ? "verify_failed" :
				   storage_state_reason(ret), ret);
		return;
	}
	storage.applied = true;
	storage.applied_cg = bg;
	storage.applied_major = storage_cfg.major;
	storage.applied_minor = storage_cfg.minor;
	storage.old_limit = old;
	storage.applied_limit = readback;
	storage.last_current = readback;
	storage.hold_until = now + msecs_to_jiffies(storage_cfg.hold_ms);
	lipton_feature_set(feature, LIPTON_ACTIVE, "background_write_cap", 0);
}

/* -------------------------- sysfs attributes ---------------------------- */

static ssize_t storage_enabled_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n",
			  READ_ONCE(lipton_storage_feature.enabled) ? 1U : 0U);
}

static ssize_t storage_enabled_store(struct kobject *kobj,
				     struct kobj_attribute *attr,
				     const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value > 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_storage_feature.enabled = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t storage_state_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	enum lipton_state state;

	mutex_lock(&lipton_core_lock);
	state = lipton_storage_feature.state;
	mutex_unlock(&lipton_core_lock);
	return sysfs_emit(buf, "%s\n", lipton_state_name(state));
}

static ssize_t storage_cap_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", READ_ONCE(storage_cfg.write_cap_mb));
}

static ssize_t storage_cap_store(struct kobject *kobj,
				 struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value < 8 || value > 256)
		return -ERANGE;
	mutex_lock(&lipton_core_lock);
	storage_cfg.write_cap_mb = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t storage_hold_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", READ_ONCE(storage_cfg.hold_ms));
}

static ssize_t storage_hold_store(struct kobject *kobj,
				  struct kobj_attribute *attr,
				  const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value < 200 || value > 5000)
		return -ERANGE;
	mutex_lock(&lipton_core_lock);
	storage_cfg.hold_ms = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t storage_device_show(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	u32 major, minor;

	mutex_lock(&lipton_core_lock);
	major = storage_cfg.major;
	minor = storage_cfg.minor;
	mutex_unlock(&lipton_core_lock);
	return sysfs_emit(buf, "%u:%u\n", major, minor);
}

static ssize_t storage_device_store(struct kobject *kobj,
				    struct kobj_attribute *attr,
				    const char *buf, size_t count)
{
	unsigned int major, minor;
	const char *tail;
	int consumed = 0;

	if (sscanf(buf, "%u:%u%n", &major, &minor, &consumed) != 2)
		return -EINVAL;
	tail = skip_spaces(buf + consumed);
	if (*tail)
		return -EINVAL;
	if (major > 4095 || minor > 0xfffff)
		return -ERANGE;
	if (!major && minor)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	storage_cfg.major = major;
	storage_cfg.minor = minor;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static void storage_limit_line(char *buf, ssize_t size, int *off,
			       const char *prefix,
			       const struct lipton_io_limit *lim)
{
	*off += scnprintf(buf + *off, size - *off,
			  "%s.unlimited=%u\n%s.rbps_bytes=%llu\n%s.wbps_bytes=%llu\n%s.riops=%u\n%s.wiops=%u\n",
			  prefix, lim->rbps == 0 && lim->wbps == 0 &&
			  lim->riops == 0 && lim->wiops == 0 ? 1U : 0U,
			  prefix, (unsigned long long)lim->rbps,
			  prefix, (unsigned long long)lim->wbps,
			  prefix, lim->riops, prefix, lim->wiops);
}

static ssize_t storage_readback_show(struct kobject *kobj,
				     struct kobj_attribute *attr, char *buf)
{
	ssize_t size = PAGE_SIZE;
	int off = 0;
	struct lipton_io_limit cur = storage.last_current;
	struct lipton_io_limit old = storage.old_limit;
	struct lipton_io_limit applied = storage.applied_limit;

	mutex_lock(&lipton_core_lock);
	off += scnprintf(buf + off, size - off,
			 "device=%u:%u\nconfigured_cap_bytes=%llu\nhold_ms=%u\napplied_by_lipton=%u\nlast_current_unlimited=%u\nlast_current_wbps_bytes=%llu\n",
			 storage_cfg.major, storage_cfg.minor,
			 (unsigned long long)storage_cap_bytes(),
			 storage_cfg.hold_ms,
			 storage.applied ? 1U : 0U,
			 storage.have_current && cur.rbps == 0 &&
			 cur.wbps == 0 && cur.riops == 0 &&
			 cur.wiops == 0 ? 1U : 0U,
			 (unsigned long long)(storage.have_current ?
					      cur.wbps : 0));
	off += scnprintf(buf + off, size - off,
			 "saved_baseline_unlimited=%u\nsaved_baseline_wbps_bytes=%llu\nlipton_applied_wbps_bytes=%llu\n",
			 old.rbps == 0 && old.wbps == 0 && old.riops == 0 &&
			 old.wiops == 0 ? 1U : 0U,
			 (unsigned long long)old.wbps,
			 (unsigned long long)(storage.applied ? applied.wbps : 0));
	storage_limit_line(buf, size, &off, "applied", &applied);
	off += scnprintf(buf + off, size - off,
			 "hold_remaining_ms=%lu\n",
			 storage.applied && storage.hold_until &&
			 time_before(jiffies, storage.hold_until) ?
			 jiffies_to_msecs(storage.hold_until - jiffies) : 0);
	mutex_unlock(&lipton_core_lock);
	return off;
}

static ssize_t storage_reset_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value != 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_storage_reset_config_locked();
	lipton_storage_restore_locked();
	lipton_storage_feature.enabled = false;
	lipton_feature_set(&lipton_storage_feature, LIPTON_DISABLED,
			   "reset", 0);
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

void lipton_storage_reset_config_locked(void)
{
	storage_cfg.write_cap_mb = STORAGE_DEFAULT_WRITE_CAP_MB;
	storage_cfg.hold_ms = STORAGE_DEFAULT_HOLD_MS;
	storage_cfg.major = 0;
	storage_cfg.minor = 0;
	storage.cooldown_until = 0;
	storage.have_current = false;
	storage_release_locked();
}

static struct kobj_attribute storage_enabled_attr =
	__ATTR(enabled, 0600, storage_enabled_show, storage_enabled_store);
static struct kobj_attribute storage_state_attr =
	__ATTR(state, 0400, storage_state_show, NULL);
static struct kobj_attribute storage_cap_attr =
	__ATTR(write_cap_mb, 0600, storage_cap_show, storage_cap_store);
static struct kobj_attribute storage_hold_attr =
	__ATTR(hold_ms, 0600, storage_hold_show, storage_hold_store);
static struct kobj_attribute storage_device_attr =
	__ATTR(device, 0600, storage_device_show, storage_device_store);
static struct kobj_attribute storage_readback_attr =
	__ATTR(readback, 0400, storage_readback_show, NULL);
static struct kobj_attribute storage_reset_attr =
	__ATTR(reset, 0200, NULL, storage_reset_store);

static struct attribute *storage_attrs[] = {
	&storage_enabled_attr.attr,
	&storage_state_attr.attr,
	&storage_cap_attr.attr,
	&storage_hold_attr.attr,
	&storage_device_attr.attr,
	&storage_readback_attr.attr,
	&storage_reset_attr.attr,
	NULL,
};

static const struct attribute_group storage_group = {
	.attrs = storage_attrs,
};

int lipton_storage_init(void)
{
	struct kobject *kobj = kobject_create_and_add("storage",
						      lipton_root_kobject());
	if (!kobj)
		return -ENOMEM;
	return sysfs_create_group(kobj, &storage_group);
}
