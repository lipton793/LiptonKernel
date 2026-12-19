// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lipton App Continuity - bounded, pressure-aware memory.low protection.
 *
 * The active top-app and foreground memory cgroups receive a share of a
 * bounded memory.low budget sized from their current resident memory.  The
 * budget is halved under memory PSI pressure and released when the system is
 * fully memory-stalled.  memory.low is best-effort protection: LMKD, OOM,
 * cgroup high/max, ZRAM and direct reclaim keep working unchanged.
 */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/jiffies.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/string.h>
#include <linux/math64.h>

#include "lipton_internal.h"

#define CONT_TARGETS 2

struct cont_target_runtime {
	bool applied;
	u64 saved_low;
	u64 applied_low;
	u64 last_usage;
	u64 last_low;
	u64 last_refault;
	u64 refault_bps;
	unsigned long prev_refault_jiffies;
	unsigned long cooldown_until;
};

static struct cont_config {
	u32 budget_mb;
} cont_cfg = {
	.budget_mb = 256,
};

static struct cont_target_runtime cont[CONT_TARGETS];
static u64 cont_share_bytes;
static u64 cont_budget_effective;
static bool cont_reduced_by_pressure;

static const enum lipton_cg_role cont_roles[CONT_TARGETS] = {
	LIPTON_CG_TOP_APP, LIPTON_CG_FOREGROUND,
};
static const char *const cont_names[CONT_TARGETS] = {
	"top_app", "foreground",
};

static u64 cont_effective_budget(void)
{
	u64 configured = (u64)cont_cfg.budget_mb << 20;
	u64 cap = ((u64)totalram_pages() * PAGE_SIZE) / 8;

	return min(configured, cap);
}

static int cont_release_one_locked(int idx)
{
	struct cont_target_runtime *t = &cont[idx];
	struct cgroup *cg;
	u64 cur = 0, low = 0, refault = 0, readback = 0;
	int ret;

	if (!t->applied)
		return 0;
	cg = lipton_cgroup_get_locked(cont_roles[idx]);
	if (!cg) {
		t->applied = false;
		return 0;
	}
	ret = lipton_cgroup_memory_get(cg, &cur, &low, &refault);
	if (ret == -ENOENT) {
		t->applied = false;
		return 0;
	}
	if (ret)
		return ret;
	if (low != t->applied_low) {
		/* Someone else changed memory.low: do not clobber it. */
		t->applied = false;
		return 0;
	}
	ret = lipton_cgroup_memory_set_low(cg, t->saved_low, &readback);
	if (ret)
		return ret;
	if (readback != t->saved_low)
		return -EIO;
	t->applied = false;
	t->applied_low = 0;
	t->saved_low = 0;
	return 0;
}

void lipton_continuity_restore_locked(void)
{
	int i;

	for (i = 0; i < CONT_TARGETS; i++)
		cont_release_one_locked(i);
}

void lipton_continuity_tick(void)
{
	struct lipton_feature *feature = &lipton_cont_feature;
	struct cont_target_runtime *t;
	struct cgroup *cg;
	u64 budget, share, target, cur, low, refault, readback, delta, rate;
	unsigned long now = jiffies, elapsed;
	int populated = 0, applied_count = 0, any_error = 0;
	int i, ret;
	bool platform_protected = false, in_cooldown = false;

	if (!IS_ENABLED(CONFIG_LIPTON_APP_CONTINUITY)) {
		lipton_continuity_restore_locked();
		lipton_feature_set(feature, LIPTON_UNAVAILABLE, "not_compiled", 0);
		return;
	}
	if (!feature->enabled) {
		for (i = 0; i < CONT_TARGETS; i++) {
			ret = cont_release_one_locked(i);
			if (ret)
				any_error = ret;
		}
		if (any_error)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", any_error);
		else
			lipton_feature_set(feature, LIPTON_DISABLED,
					   "disabled", 0);
		return;
	}
	if (!lipton_psi.available) {
		lipton_continuity_restore_locked();
		lipton_feature_set(feature, LIPTON_UNAVAILABLE,
				   "psi_unavailable", 0);
		return;
	}
	if (!lipton_cgroup_get_locked(LIPTON_CG_TOP_APP) &&
	    !lipton_cgroup_get_locked(LIPTON_CG_FOREGROUND)) {
		lipton_continuity_restore_locked();
		lipton_feature_set(feature, LIPTON_UNAVAILABLE,
				   "missing_cgroup", 0);
		return;
	}
	for (i = 0; i < CONT_TARGETS; i++)
		if (lipton_cgroup_populated_locked(cont_roles[i]))
			populated++;
	if (!populated) {
		for (i = 0; i < CONT_TARGETS; i++) {
			ret = cont_release_one_locked(i);
			if (ret)
				any_error = ret;
			cont[i].prev_refault_jiffies = 0;
			cont[i].refault_bps = 0;
		}
		if (any_error)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", any_error);
		else
			lipton_feature_set(feature, LIPTON_WAITING,
					   "no_application_tasks", 0);
		return;
	}

	/* Under full memory stall our extra protection yields completely. */
	if (lipton_psi.mem_full) {
		for (i = 0; i < CONT_TARGETS; i++) {
			ret = cont_release_one_locked(i);
			if (ret)
				any_error = ret;
		}
		cont_reduced_by_pressure = false;
		if (any_error)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", any_error);
		else
			lipton_feature_set(feature, LIPTON_LIMITED,
					   "high_memory_pressure", 0);
		return;
	}

	budget = cont_effective_budget();
	cont_budget_effective = budget;
	share = budget / populated;
	cont_reduced_by_pressure = lipton_psi.mem;
	if (cont_reduced_by_pressure)
		share /= 2;
	share = round_down(share, PAGE_SIZE);
	cont_share_bytes = share;

	for (i = 0; i < CONT_TARGETS; i++) {
		t = &cont[i];
		if (!lipton_cgroup_populated_locked(cont_roles[i])) {
			ret = cont_release_one_locked(i);
			if (ret)
				any_error = ret;
			t->prev_refault_jiffies = 0;
			t->refault_bps = 0;
			t->last_usage = 0;
			t->last_refault = 0;
			continue;
		}
		cg = lipton_cgroup_get_locked(cont_roles[i]);
		if (!cg)
			continue;

		ret = lipton_cgroup_memory_get(cg, &cur, &low, &refault);
		if (ret) {
			any_error = ret;
			continue;
		}
		/* Track cumulative file workingset refaults; profile is aggregate. */
		delta = 0;
		if (t->prev_refault_jiffies && refault >= t->last_refault)
			delta = refault - t->last_refault;
		elapsed = now - t->prev_refault_jiffies;
		rate = 0;
		if (elapsed && delta)
			rate = mul_u64_u64_div_u64(delta, HZ, elapsed);
		t->refault_bps = rate;
		t->prev_refault_jiffies = now;
		t->last_refault = refault;
		t->last_usage = cur;
		t->last_low = low;

		target = min(share, cur);
		target = round_down(target, PAGE_SIZE);

		if (t->applied) {
			if (low != t->applied_low) {
				/* Platform overwrote our value: relinquish cleanly. */
				t->applied = false;
				t->applied_low = 0;
				t->saved_low = 0;
				t->cooldown_until = now + HZ;
				continue;
			}
			if (!target || target <= t->saved_low) {
				ret = cont_release_one_locked(i);
				if (ret)
					any_error = ret;
				continue;
			}
			if (target != t->applied_low) {
				ret = lipton_cgroup_memory_set_low(cg, target,
								   &readback);
				if (ret || readback != target) {
					any_error = ret ?: -EIO;
					continue;
				}
				t->applied_low = target;
				t->last_low = readback;
			}
			applied_count++;
			continue;
		}

		if (!target) {
			t->last_low = low;
			continue;
		}
		if (low >= target) {
			platform_protected = true;
			continue;
		}
		if (time_before(now, t->cooldown_until)) {
			in_cooldown = true;
			continue;
		}
		ret = lipton_cgroup_memory_set_low(cg, target, &readback);
		if (ret || readback != target) {
			any_error = ret ?: -EIO;
			continue;
		}
		t->applied = true;
		t->saved_low = low;
		t->applied_low = readback;
		t->last_low = readback;
		applied_count++;
	}

	if (any_error) {
		lipton_feature_set(feature, LIPTON_ERROR,
				   "apply_or_read_failed", any_error);
		return;
	}
	if (applied_count) {
		if (cont_reduced_by_pressure)
			lipton_feature_set(feature, LIPTON_LIMITED,
					   "memory_pressure_scaled", 0);
		else
			lipton_feature_set(feature, LIPTON_ACTIVE,
					   "working_set_protected", 0);
		return;
	}
	if (platform_protected)
		lipton_feature_set(feature, LIPTON_WAITING,
				   "platform_protection", 0);
	else if (in_cooldown)
		lipton_feature_set(feature, LIPTON_WAITING, "cooldown", 0);
	else
		lipton_feature_set(feature, LIPTON_WAITING,
				   "no_eligible_working_set", 0);
}

/* -------------------------- sysfs attributes ---------------------------- */

static ssize_t cont_enabled_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n",
			  READ_ONCE(lipton_cont_feature.enabled) ? 1U : 0U);
}

static ssize_t cont_enabled_store(struct kobject *kobj,
				  struct kobj_attribute *attr,
				  const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value > 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_cont_feature.enabled = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t cont_state_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	enum lipton_state state;

	mutex_lock(&lipton_core_lock);
	state = lipton_cont_feature.state;
	mutex_unlock(&lipton_core_lock);
	return sysfs_emit(buf, "%s\n", lipton_state_name(state));
}

static ssize_t cont_budget_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", READ_ONCE(cont_cfg.budget_mb));
}

static ssize_t cont_budget_store(struct kobject *kobj,
				 struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value < 16 || value > 1024)
		return -ERANGE;
	mutex_lock(&lipton_core_lock);
	cont_cfg.budget_mb = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t cont_readback_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	ssize_t size = PAGE_SIZE;
	int off = 0, i;

	mutex_lock(&lipton_core_lock);
	off += scnprintf(buf + off, size - off,
			 "configured_budget_mb=%u\neffective_budget_bytes=%llu\nshare_bytes=%llu\npressure_scaled=%u\n",
			 cont_cfg.budget_mb,
			 (unsigned long long)cont_budget_effective,
			 (unsigned long long)cont_share_bytes,
			 cont_reduced_by_pressure ? 1U : 0U);
	for (i = 0; i < CONT_TARGETS; i++) {
		const struct cont_target_runtime *t = &cont[i];

		off += scnprintf(buf + off, size - off,
				 "%s.present=%u\n%s.current_bytes=%llu\n%s.low_bytes=%llu\n%s.applied_bytes=%llu\n%s.saved_low_bytes=%llu\n%s.refault_file_bytes=%llu\n%s.refault_rate_bps=%llu\n",
				 cont_names[i],
				 lipton_cgroup_populated_locked(cont_roles[i]) ? 1U : 0U,
				 cont_names[i], (unsigned long long)t->last_usage,
				 cont_names[i], (unsigned long long)t->last_low,
				 cont_names[i],
				 (unsigned long long)(t->applied ? t->applied_low : 0),
				 cont_names[i],
				 (unsigned long long)t->saved_low,
				 cont_names[i], (unsigned long long)t->last_refault,
				 cont_names[i], (unsigned long long)t->refault_bps);
	}
	mutex_unlock(&lipton_core_lock);
	return off;
}

static ssize_t cont_reset_store(struct kobject *kobj,
				struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value != 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_continuity_reset_config_locked();
	lipton_continuity_restore_locked();
	lipton_cont_feature.enabled = false;
	lipton_feature_set(&lipton_cont_feature, LIPTON_DISABLED, "reset", 0);
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

void lipton_continuity_reset_config_locked(void)
{
	int i;

	cont_cfg.budget_mb = 256;
	cont_share_bytes = 0;
	cont_budget_effective = 0;
	cont_reduced_by_pressure = false;
	for (i = 0; i < CONT_TARGETS; i++) {
		cont[i].prev_refault_jiffies = 0;
		cont[i].refault_bps = 0;
		cont[i].cooldown_until = 0;
	}
	lipton_continuity_restore_locked();
}

static struct kobj_attribute cont_enabled_attr =
	__ATTR(enabled, 0600, cont_enabled_show, cont_enabled_store);
static struct kobj_attribute cont_state_attr =
	__ATTR(state, 0400, cont_state_show, NULL);
static struct kobj_attribute cont_budget_attr =
	__ATTR(budget_mb, 0600, cont_budget_show, cont_budget_store);
static struct kobj_attribute cont_readback_attr =
	__ATTR(readback, 0400, cont_readback_show, NULL);
static struct kobj_attribute cont_reset_attr =
	__ATTR(reset, 0200, NULL, cont_reset_store);

static struct attribute *cont_attrs[] = {
	&cont_enabled_attr.attr,
	&cont_state_attr.attr,
	&cont_budget_attr.attr,
	&cont_readback_attr.attr,
	&cont_reset_attr.attr,
	NULL,
};

static const struct attribute_group cont_group = {
	.attrs = cont_attrs,
};

int lipton_continuity_init(void)
{
	struct kobject *kobj = kobject_create_and_add("continuity",
						      lipton_root_kobject());
	if (!kobj)
		return -ENOMEM;
	return sysfs_create_group(kobj, &cont_group);
}
