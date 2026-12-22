// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lipton App Continuity - bounded, pressure-aware memory.low protection.
 *
 * Android ROMs use different memory-cgroup layouts: some keep top-app /
 * foreground groups on the memory hierarchy, while newer hybrid layouts put
 * each application process in its own pid_X memory cgroup under apps/uid_Y
 * while cpu/blkio remain on legacy v1 hierarchies.  This implementation
 * follows application tasks in the cpu hierarchy's top-app/foreground groups
 * to their actual memory cgroup objects, so it works on both layouts without
 * assuming a v2 path name.
 *
 * The protection is best-effort memory.low only.  LMKD, OOM, cgroup
 * high/max, ZRAM and direct reclaim remain untouched.
 */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/cred.h>
#include <linux/uidgid.h>
#include <linux/cgroup.h>
#include <linux/jiffies.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/string.h>
#include <linux/math64.h>

#include "lipton_internal.h"

#define CONT_MAX_TARGETS 16

struct cont_target {
	struct mem_cgroup *memcg; /* ref held while non-NULL */
	bool active;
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

static struct cont_target cont[CONT_MAX_TARGETS];
static u64 cont_share_bytes;
static u64 cont_budget_effective;
static bool cont_reduced_by_pressure;
static unsigned int cont_active_targets;

static u64 cont_effective_budget(void)
{
	u64 configured = (u64)cont_cfg.budget_mb << 20;
	u64 cap = ((u64)totalram_pages() * PAGE_SIZE) / 8;

	return min(configured, cap);
}

static int cont_release_target_locked(struct cont_target *t)
{
	u64 cur = 0, low = 0, refault = 0, readback = 0;
	int ret;

	if (!t->memcg)
		return 0;
	ret = lipton_memcg_get_info(t->memcg, &cur, &low, &refault);
	if (ret)
		return ret;
	if (!t->applied) {
		t->last_low = low;
		return 0;
	}
	if (low != t->applied_low) {
		/* Someone else changed memory.low: do not clobber it. */
		t->applied = false;
		t->applied_low = 0;
		t->saved_low = 0;
		return 0;
	}
	ret = lipton_memcg_set_low(t->memcg, t->saved_low, &readback);
	if (ret)
		return ret;
	if (readback != t->saved_low)
		return -EIO;
	t->applied = false;
	t->applied_low = 0;
	t->saved_low = 0;
	t->last_low = readback;
	return 0;
}

static void cont_forget_target_locked(struct cont_target *t)
{
	if (t->memcg)
		lipton_memcg_put(t->memcg);
	memset(t, 0, sizeof(*t));
}

static int cont_restore_all_locked(void)
{
	int i, first_err = 0;

	for (i = 0; i < CONT_MAX_TARGETS; i++) {
		int ret;

		if (!cont[i].memcg)
			continue;
		ret = cont_release_target_locked(&cont[i]);
		if (ret) {
			if (!first_err)
				first_err = ret;
			continue; /* keep ref to retry restore next tick */
		}
		cont_forget_target_locked(&cont[i]);
	}
	cont_active_targets = 0;
	cont_share_bytes = 0;
	return first_err;
}

void lipton_continuity_restore_locked(void)
{
	cont_restore_all_locked();
}

/* Collect unique application memory cgroups of foreground tasks. */
static int cont_collect_active_locked(struct mem_cgroup **out)
{
	static const enum lipton_cg_role roles[2] = {
		LIPTON_CG_TOP_APP, LIPTON_CG_FOREGROUND,
	};
	int n = 0, r;

	for (r = 0; r < ARRAY_SIZE(roles) && n < CONT_MAX_TARGETS; r++) {
		struct cgroup *cg;
		struct css_task_iter it;
		struct task_struct *task;

		if (!lipton_cgroup_populated_locked(roles[r]))
			continue;
		cg = lipton_cgroup_get_locked(roles[r]);
		if (!cg)
			continue;
		css_task_iter_start(&cg->self, CSS_TASK_ITER_PROCS, &it);
		while ((task = css_task_iter_next(&it))) {
			kuid_t kuid;
			uid_t uid;
			struct mem_cgroup *memcg;
			bool duplicate = false;
			int i;

			if (task->flags & PF_KTHREAD)
				continue;
			kuid = task_uid(task);
			if (!uid_valid(kuid))
				continue;
			uid = __kuid_val(kuid);
			if (!((uid >= 10000 && uid <= 19999) ||
			      (uid >= 90000 && uid <= 99999)))
				continue;
			memcg = lipton_memcg_get_from_task(task);
			if (IS_ERR(memcg))
				continue;
			for (i = 0; i < n; i++) {
				if (out[i] == memcg) {
					duplicate = true;
					break;
				}
			}
			if (duplicate || n >= CONT_MAX_TARGETS) {
				lipton_memcg_put(memcg);
				continue;
			}
			out[n++] = memcg;
		}
		css_task_iter_end(&it);
	}
	return n;
}

void lipton_continuity_tick(void)
{
	struct lipton_feature *feature = &lipton_cont_feature;
	struct mem_cgroup *active[CONT_MAX_TARGETS] = { };
	u64 budget, share, target, cur, low, refault, readback, delta, rate;
	unsigned long now = jiffies, elapsed;
	int nactive = 0, applied_count = 0, any_error = 0;
	int i, j, ret;
	bool platform_protected = false, in_cooldown = false;

	if (!feature->enabled) {
		ret = cont_restore_all_locked();
		if (ret)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", ret);
		else
			lipton_feature_set(feature, LIPTON_DISABLED,
					   "disabled", 0);
		return;
	}
	if (!lipton_psi.available) {
		ret = cont_restore_all_locked();
		lipton_feature_set(feature,
				   ret ? LIPTON_ERROR : LIPTON_UNAVAILABLE,
				   ret ? "restore_failed" : "psi_unavailable",
				   ret);
		return;
	}
	if (!lipton_memcg_is_available()) {
		ret = cont_restore_all_locked();
		lipton_feature_set(feature,
				   ret ? LIPTON_ERROR : LIPTON_UNAVAILABLE,
				   ret ? "restore_failed" :
				   "memory_controller_unavailable", ret);
		return;
	}
	if (!lipton_cgroup_get_locked(LIPTON_CG_TOP_APP) &&
	    !lipton_cgroup_get_locked(LIPTON_CG_FOREGROUND)) {
		ret = cont_restore_all_locked();
		lipton_feature_set(feature,
				   ret ? LIPTON_ERROR : LIPTON_UNAVAILABLE,
				   ret ? "restore_failed" : "missing_cgroup",
				   ret);
		return;
	}

	/* Under full memory stall our extra protection yields completely. */
	if (lipton_psi.mem_full) {
		ret = cont_restore_all_locked();
		cont_reduced_by_pressure = false;
		if (ret)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", ret);
		else
			lipton_feature_set(feature, LIPTON_LIMITED,
					   "high_memory_pressure", 0);
		return;
	}

	for (i = 0; i < CONT_MAX_TARGETS; i++)
		cont[i].active = false;
	nactive = cont_collect_active_locked(active);

	/* Match collected memcg refs with existing targets or allocate slots. */
	for (i = 0; i < nactive; i++) {
		struct cont_target *slot = NULL;

		for (j = 0; j < CONT_MAX_TARGETS; j++) {
			if (cont[j].memcg == active[i]) {
				slot = &cont[j];
				break;
			}
		}
		if (slot) {
			slot->active = true;
			lipton_memcg_put(active[i]); /* target holds its own ref */
			active[i] = NULL;
			continue;
		}
		for (j = 0; j < CONT_MAX_TARGETS; j++) {
			if (!cont[j].memcg) {
				slot = &cont[j];
				break;
			}
		}
		if (slot) {
			memset(slot, 0, sizeof(*slot));
			slot->memcg = active[i];
			slot->active = true;
			active[i] = NULL;
		} else {
			lipton_memcg_put(active[i]);
			active[i] = NULL;
		}
	}

	/* Release targets whose apps left top-app/foreground. */
	for (i = 0; i < CONT_MAX_TARGETS; i++) {
		if (!cont[i].memcg || cont[i].active)
			continue;
		ret = cont_release_target_locked(&cont[i]);
		if (ret) {
			any_error = ret;
			continue;
		}
		cont_forget_target_locked(&cont[i]);
	}

	if (!nactive) {
		cont_active_targets = 0;
		cont_share_bytes = 0;
		cont_reduced_by_pressure = false;
		if (any_error)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", any_error);
		else
			lipton_feature_set(feature, LIPTON_WAITING,
					   "no_application_tasks", 0);
		return;
	}

	budget = cont_effective_budget();
	cont_budget_effective = budget;
	share = budget / nactive;
	cont_reduced_by_pressure = lipton_psi.mem;
	if (cont_reduced_by_pressure)
		share /= 2;
	share = round_down(share, PAGE_SIZE);
	cont_share_bytes = share;

	for (i = 0; i < CONT_MAX_TARGETS; i++) {
		struct cont_target *t = &cont[i];

		if (!t->memcg || !t->active)
			continue;
		ret = lipton_memcg_get_info(t->memcg, &cur, &low, &refault);
		if (ret) {
			any_error = ret;
			continue;
		}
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
				t->applied = false;
				t->applied_low = 0;
				t->saved_low = 0;
				t->cooldown_until = now + HZ;
				continue;
			}
			if (!target || target <= t->saved_low) {
				ret = cont_release_target_locked(t);
				if (ret)
					any_error = ret;
				continue;
			}
			if (target != t->applied_low) {
				ret = lipton_memcg_set_low(t->memcg, target,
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
		ret = lipton_memcg_set_low(t->memcg, target, &readback);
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

	cont_active_targets = nactive;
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
			 "configured_budget_mb=%u\neffective_budget_bytes=%llu\nshare_bytes=%llu\npressure_scaled=%u\nactive_targets=%u\n",
			 cont_cfg.budget_mb,
			 (unsigned long long)cont_budget_effective,
			 (unsigned long long)cont_share_bytes,
			 cont_reduced_by_pressure ? 1U : 0U,
			 cont_active_targets);
	for (i = 0; i < CONT_MAX_TARGETS; i++) {
		const struct cont_target *t = &cont[i];

		if (!t->memcg)
			continue;
		off += scnprintf(buf + off, size - off,
				 "target.%d.present=%u\ntarget.%d.current_bytes=%llu\ntarget.%d.low_bytes=%llu\ntarget.%d.applied_bytes=%llu\ntarget.%d.saved_low_bytes=%llu\ntarget.%d.refault_file_bytes=%llu\ntarget.%d.refault_rate_bps=%llu\n",
				 i, t->active ? 1U : 0U,
				 i, (unsigned long long)t->last_usage,
				 i, (unsigned long long)t->last_low,
				 i,
				 (unsigned long long)(t->applied ? t->applied_low : 0),
				 i, (unsigned long long)t->saved_low,
				 i, (unsigned long long)t->last_refault,
				 i, (unsigned long long)t->refault_bps);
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
	cont_cfg.budget_mb = 256;
	cont_share_bytes = 0;
	cont_budget_effective = 0;
	cont_reduced_by_pressure = false;
	cont_active_targets = 0;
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
