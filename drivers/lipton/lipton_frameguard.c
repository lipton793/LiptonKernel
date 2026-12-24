// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lipton FrameGuard - bounded interactive utilisation request.
 *
 * FrameGuard never changes scheduling class, never touches frequency tables
 * and never raises a limit.  During measured CPU contention it asks the
 * scheduler, through the standard top-app cpu.uclamp.min cgroup control, to
 * treat the active app as at most target_percent busy for a short bounded
 * period.  PowerHAL/platform values are observed first and never overwritten
 * when they are already at or above our request.
 */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/sched.h>
#include <linux/jiffies.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/string.h>
#include <linux/math64.h>

#include "lipton_internal.h"

struct fg_config {
	u32 target_percent;
	u32 hold_ms;
};

struct fg_runtime {
	bool applied;
	struct cgroup *applied_cg;
	u32 saved_util;
	u32 saved_pct;
	u32 applied_util;
	unsigned long hold_until;
	unsigned long cooldown_until;
};

static struct fg_config fg_cfg = {
	.target_percent = 30,
	.hold_ms = 600,
};
static struct fg_runtime fg;

static int fg_release_locked(void)
{
	u32 util = 0, pct = 0, eff = 0;
	int ret = 0;

	if (!fg.applied)
		return 0;
	if (fg.applied_cg) {
		ret = lipton_cgroup_uclamp_get(fg.applied_cg, true,
					       &util, &pct, &eff);
		/* Restore only if the platform has not taken ownership. */
		if (!ret && util == fg.applied_util)
			ret = lipton_cgroup_uclamp_set(fg.applied_cg, true,
						       fg.saved_util,
						       fg.saved_pct);
		else if (ret == -ENOENT)
			ret = 0;
	}
	fg.applied = false;
	fg.applied_cg = NULL;
	fg.applied_util = 0;
	fg.hold_until = 0;
	return ret;
}

void lipton_frameguard_restore_locked(void)
{
	fg_release_locked();
}

static bool fg_fail_release(struct lipton_feature *feature,
			    enum lipton_state state, const char *reason)
{
	int ret = fg_release_locked();

	if (ret) {
		lipton_feature_set(feature, LIPTON_ERROR, "restore_failed", ret);
		return true;
	}
	lipton_feature_set(feature, state, reason, 0);
	return true;
}

static bool fg_pick_cgroup(struct cgroup **out)
{
	if (lipton_cgroup_populated_locked(LIPTON_CG_TOP_APP)) {
		*out = lipton_cgroup_get_locked(LIPTON_CG_TOP_APP);
		if (*out)
			return true;
	}
	if (lipton_cgroup_populated_locked(LIPTON_CG_FOREGROUND)) {
		*out = lipton_cgroup_get_locked(LIPTON_CG_FOREGROUND);
		if (*out)
			return true;
	}
	*out = NULL;
	return false;
}

void lipton_frameguard_tick(bool sustain_active)
{
	struct lipton_feature *feature = &lipton_fg_feature;
	struct cgroup *cg;
	u32 cur_util = 0, cur_pct = 0, eff = 0;
	u32 old_util, old_pct, target_util, target_pct;
	unsigned long now = jiffies;
	int ret;

	if (!IS_ENABLED(CONFIG_LIPTON_FRAMEGUARD)) {
		fg_release_locked();
		lipton_feature_set(feature, LIPTON_UNAVAILABLE, "not_compiled", 0);
		return;
	}
	if (!feature->enabled) {
		fg_fail_release(feature, LIPTON_DISABLED, "disabled");
		return;
	}
	if (!lipton_psi.available) {
		fg_fail_release(feature, LIPTON_UNAVAILABLE, "psi_unavailable");
		return;
	}
	if (!lipton_cgroup_get_locked(LIPTON_CG_TOP_APP) &&
	    !lipton_cgroup_get_locked(LIPTON_CG_FOREGROUND)) {
		fg_fail_release(feature, LIPTON_UNAVAILABLE, "missing_cgroup");
		return;
	}
	if (!fg_pick_cgroup(&cg)) {
		fg_fail_release(feature, LIPTON_WAITING,
				"no_interactive_tasks");
		return;
	}
	if (fg.applied && fg.applied_cg != cg) {
		ret = fg_release_locked();
		if (ret) {
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", ret);
			return;
		}
	}

	/* Sustain's additional stock-frequency cap always wins. */
	if (sustain_active) {
		fg_fail_release(feature, LIPTON_LIMITED, "sustain_priority");
		return;
	}

	ret = lipton_cgroup_uclamp_get(cg, true, &cur_util, &cur_pct, &eff);
	if (ret) {
		fg_fail_release(feature, LIPTON_ERROR, "read_failed");
		lipton_fg_feature.err = ret;
		return;
	}

	if (fg.applied) {
		if (cur_util != fg.applied_util) {
			/* PowerHAL/platform changed the tunable: relinquish it. */
			fg.applied = false;
			fg.applied_cg = NULL;
			fg.applied_util = 0;
			fg.hold_until = 0;
			fg.cooldown_until = now + HZ;
			lipton_feature_set(feature, LIPTON_LIMITED,
					   "platform_changed", 0);
			return;
		}
		if (lipton_psi.cpu)
			fg.hold_until = now + msecs_to_jiffies(fg_cfg.hold_ms);
		if (!fg.hold_until || time_after_eq(now, fg.hold_until)) {
			fg_fail_release(feature, LIPTON_WAITING,
					"hold_expired");
			return;
		}
		if (eff < fg.applied_util) {
			lipton_feature_set(feature, LIPTON_LIMITED,
					   "platform_clamp", 0);
			return;
		}
		lipton_feature_set(feature, LIPTON_ACTIVE,
				   "interactive_boost_verified", 0);
		return;
	}

	if (!lipton_psi.cpu) {
		lipton_feature_set(feature, LIPTON_WAITING,
				   "no_cpu_contention", 0);
		return;
	}
	if (time_before(now, fg.cooldown_until)) {
		lipton_feature_set(feature, LIPTON_WAITING, "cooldown", 0);
		return;
	}

	target_util = DIV_ROUND_CLOSEST(fg_cfg.target_percent *
					SCHED_CAPACITY_SCALE, 100);
	target_pct = DIV_ROUND_CLOSEST_ULL((u64)target_util * 10000,
					   SCHED_CAPACITY_SCALE);
	if (cur_util > target_util) {
		lipton_feature_set(feature, LIPTON_WAITING,
				   "platform_already_higher", 0);
		return;
	}
	if (cur_util == target_util) {
		lipton_feature_set(feature, LIPTON_WAITING,
				   "platform_already_equal", 0);
		return;
	}

	old_util = cur_util;
	old_pct = cur_pct;
	ret = lipton_cgroup_uclamp_set(cg, true, target_util, target_pct);
	if (ret) {
		lipton_feature_set(feature, LIPTON_ERROR, "apply_failed", ret);
		return;
	}
	ret = lipton_cgroup_uclamp_get(cg, true, &cur_util, &cur_pct, &eff);
	if (ret || cur_util != target_util) {
		/* Undo only if our value is still present. */
		if (!ret && cur_util == target_util)
			lipton_cgroup_uclamp_set(cg, true, old_util, old_pct);
		lipton_feature_set(feature, LIPTON_ERROR, "verify_failed",
				   ret ?: -EIO);
		return;
	}

	fg.applied = true;
	fg.applied_cg = cg;
	fg.saved_util = old_util;
	fg.saved_pct = old_pct;
	fg.applied_util = target_util;
	fg.hold_until = now + msecs_to_jiffies(fg_cfg.hold_ms);
	lipton_feature_set(feature,
			   eff < target_util ? LIPTON_LIMITED : LIPTON_ACTIVE,
			   eff < target_util ? "platform_clamp" :
			   "interactive_boost_verified", 0);
}

/* -------------------------- sysfs attributes ---------------------------- */

static ssize_t fg_enabled_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n",
			  READ_ONCE(lipton_fg_feature.enabled) ? 1U : 0U);
}

static ssize_t fg_enabled_store(struct kobject *kobj,
				struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value > 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_fg_feature.enabled = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t fg_state_show(struct kobject *kobj,
			     struct kobj_attribute *attr, char *buf)
{
	enum lipton_state state;

	mutex_lock(&lipton_core_lock);
	state = lipton_fg_feature.state;
	mutex_unlock(&lipton_core_lock);
	return sysfs_emit(buf, "%s\n", lipton_state_name(state));
}

static ssize_t fg_target_percent_show(struct kobject *kobj,
				      struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", READ_ONCE(fg_cfg.target_percent));
}

static ssize_t fg_target_percent_store(struct kobject *kobj,
				       struct kobj_attribute *attr,
				       const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value < 10 || value > 60)
		return -ERANGE;
	mutex_lock(&lipton_core_lock);
	fg_cfg.target_percent = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t fg_hold_ms_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", READ_ONCE(fg_cfg.hold_ms));
}

static ssize_t fg_hold_ms_store(struct kobject *kobj,
				struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value < 200 || value > 2000)
		return -ERANGE;
	mutex_lock(&lipton_core_lock);
	fg_cfg.hold_ms = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t fg_readback_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	struct cgroup *cg = NULL;
	const char *cg_name = "none";
	u32 util = 0, pct = 0, eff = 0;
	bool applied;
	unsigned long hold_remaining = 0;
	int ret = 0;

	mutex_lock(&lipton_core_lock);
	applied = fg.applied;
	if (applied) {
		cg = fg.applied_cg;
		cg_name = cg == lipton_cgroup_peek_locked(LIPTON_CG_TOP_APP) ?
			  "top-app" : "foreground";
	} else if (lipton_cgroup_populated_locked(LIPTON_CG_TOP_APP)) {
		cg = lipton_cgroup_peek_locked(LIPTON_CG_TOP_APP);
		cg_name = "top-app";
	} else if (lipton_cgroup_populated_locked(LIPTON_CG_FOREGROUND)) {
		cg = lipton_cgroup_peek_locked(LIPTON_CG_FOREGROUND);
		cg_name = "foreground";
	}
	if (cg)
		ret = lipton_cgroup_uclamp_get(cg, true, &util, &pct, &eff);
	if (applied && fg.hold_until &&
	    time_before(jiffies, fg.hold_until))
		hold_remaining = jiffies_to_msecs(fg.hold_until - jiffies);
	mutex_unlock(&lipton_core_lock);

	return sysfs_emit(buf,
			  "cgroup=%s\nrequested_util=%u\nrequested_percent=%u.%02u\neffective_util=%u\napplied_by_lipton=%u\nhold_remaining_ms=%lu\nread_error=%d\n",
			  cg_name, util, pct / 100, pct % 100, eff,
			  applied ? 1U : 0U, hold_remaining,
			  ret < 0 ? ret : 0);
}

static ssize_t fg_reset_store(struct kobject *kobj,
			      struct kobj_attribute *attr,
			      const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value != 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_frameguard_reset_config_locked();
	lipton_frameguard_restore_locked();
	lipton_fg_feature.enabled = false;
	lipton_feature_set(&lipton_fg_feature, LIPTON_DISABLED, "reset", 0);
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

void lipton_frameguard_reset_config_locked(void)
{
	fg_cfg.target_percent = 30;
	fg_cfg.hold_ms = 600;
	fg.cooldown_until = 0;
	fg_release_locked();
}

static struct kobj_attribute fg_enabled_attr =
	__ATTR(enabled, 0600, fg_enabled_show, fg_enabled_store);
static struct kobj_attribute fg_state_attr =
	__ATTR(state, 0400, fg_state_show, NULL);
static struct kobj_attribute fg_target_attr =
	__ATTR(target_percent, 0600, fg_target_percent_show,
	       fg_target_percent_store);
static struct kobj_attribute fg_hold_attr =
	__ATTR(hold_ms, 0600, fg_hold_ms_show, fg_hold_ms_store);
static struct kobj_attribute fg_readback_attr =
	__ATTR(readback, 0400, fg_readback_show, NULL);
static struct kobj_attribute fg_reset_attr =
	__ATTR(reset, 0200, NULL, fg_reset_store);

static struct attribute *fg_attrs[] = {
	&fg_enabled_attr.attr,
	&fg_state_attr.attr,
	&fg_target_attr.attr,
	&fg_hold_attr.attr,
	&fg_readback_attr.attr,
	&fg_reset_attr.attr,
	NULL,
};

static const struct attribute_group fg_group = {
	.attrs = fg_attrs,
};

int lipton_frameguard_init(void)
{
	struct kobject *kobj = kobject_create_and_add("frameguard",
						      lipton_root_kobject());
	if (!kobj)
		return -ENOMEM;
	return sysfs_create_group(kobj, &fg_group);
}
