// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lipton Predictive Launch - kernel coordination and prefetch budget.
 *
 * Package paths, file profiles and prefetch policy deliberately live in the
 * privileged userspace Launch agent.  The kernel only arbitrates whether a
 * prefetch budget is currently allowed: sustained thermal limiting, memory
 * pressure, I/O pressure and unavailable PSI deny or shrink it.  The agent
 * checks the budget before every speculative read and posts a heartbeat.
 */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/string.h>

#include "lipton_internal.h"

#define PREDICT_AGENT_TTL_MS 15000
#define PREDICT_DEFAULT_READAHEAD_MB 32

enum predict_activity {
	PREDICT_AGENT_NONE = 0,
	PREDICT_AGENT_IDLE,
	PREDICT_AGENT_LEARNING,
	PREDICT_AGENT_PREFETCHING,
	PREDICT_AGENT_LIMITED,
};

struct predict_runtime {
	u32 readahead_mb;
	enum predict_activity activity;
	unsigned long heartbeat;
	bool allowed;
	u32 budget_mb;
	const char *budget_reason;
};

static struct predict_runtime predict_cfg = {
	.readahead_mb = PREDICT_DEFAULT_READAHEAD_MB,
	.activity = PREDICT_AGENT_NONE,
	.budget_reason = "agent_inactive",
};

static const char *predict_agent_name(enum predict_activity activity)
{
	switch (activity) {
	case PREDICT_AGENT_IDLE:
		return "idle";
	case PREDICT_AGENT_LEARNING:
		return "learning";
	case PREDICT_AGENT_PREFETCHING:
		return "prefetching";
	case PREDICT_AGENT_LIMITED:
		return "limited";
	case PREDICT_AGENT_NONE:
	default:
		return "none";
	}
}

void lipton_predict_restore_locked(void)
{
	predict_cfg.activity = PREDICT_AGENT_NONE;
	predict_cfg.heartbeat = 0;
	predict_cfg.allowed = false;
	predict_cfg.budget_mb = 0;
	predict_cfg.budget_reason = "agent_inactive";
}

void lipton_predict_tick(bool sustain_active)
{
	struct lipton_feature *feature = &lipton_predict_feature;
	unsigned long now = jiffies;
	bool fresh;
	const char *reason;

	if (!IS_ENABLED(CONFIG_LIPTON_PREDICTIVE_LAUNCH)) {
		lipton_predict_restore_locked();
		lipton_feature_set(feature, LIPTON_UNAVAILABLE, "not_compiled", 0);
		return;
	}
	if (!feature->enabled) {
		lipton_predict_restore_locked();
		lipton_feature_set(feature, LIPTON_DISABLED, "disabled", 0);
		return;
	}
	if (!lipton_psi.available) {
		predict_cfg.allowed = false;
		predict_cfg.budget_mb = 0;
		predict_cfg.budget_reason = "psi_unavailable";
		lipton_feature_set(feature, LIPTON_UNAVAILABLE,
				   "psi_unavailable", 0);
		return;
	}

	reason = "ok";
	predict_cfg.allowed = true;
	if (sustain_active) {
		predict_cfg.allowed = false;
		reason = "sustain_priority";
	} else if (lipton_psi.mem_full || lipton_psi.mem) {
		predict_cfg.allowed = false;
		reason = "memory_pressure";
	} else if (lipton_psi.io) {
		predict_cfg.allowed = false;
		reason = "io_pressure";
	}
	predict_cfg.budget_reason = reason;
	predict_cfg.budget_mb = predict_cfg.allowed ?
				predict_cfg.readahead_mb : 0;

	if (!predict_cfg.allowed) {
		lipton_feature_set(feature, LIPTON_LIMITED, reason, 0);
		return;
	}

	fresh = predict_cfg.heartbeat &&
		time_before(now, predict_cfg.heartbeat +
			    msecs_to_jiffies(PREDICT_AGENT_TTL_MS));
	if (!fresh) {
		predict_cfg.activity = PREDICT_AGENT_NONE;
		lipton_feature_set(feature, LIPTON_WAITING,
				   "agent_inactive", 0);
		return;
	}
	switch (predict_cfg.activity) {
	case PREDICT_AGENT_LEARNING:
		lipton_feature_set(feature, LIPTON_ACTIVE,
				   "agent_learning", 0);
		break;
	case PREDICT_AGENT_PREFETCHING:
		lipton_feature_set(feature, LIPTON_ACTIVE,
				   "agent_prefetching", 0);
		break;
	case PREDICT_AGENT_LIMITED:
		lipton_feature_set(feature, LIPTON_LIMITED,
				   "agent_reports_limit", 0);
		break;
	case PREDICT_AGENT_IDLE:
	case PREDICT_AGENT_NONE:
	default:
		lipton_feature_set(feature, LIPTON_WAITING, "agent_idle", 0);
		break;
	}
}

/* -------------------------- sysfs attributes ---------------------------- */

static ssize_t predict_enabled_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n",
			  READ_ONCE(lipton_predict_feature.enabled) ? 1U : 0U);
}

static ssize_t predict_enabled_store(struct kobject *kobj,
				     struct kobj_attribute *attr,
				     const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value > 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_predict_feature.enabled = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t predict_state_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	enum lipton_state state;

	mutex_lock(&lipton_core_lock);
	state = lipton_predict_feature.state;
	mutex_unlock(&lipton_core_lock);
	return sysfs_emit(buf, "%s\n", lipton_state_name(state));
}

static ssize_t predict_readahead_show(struct kobject *kobj,
				      struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", READ_ONCE(predict_cfg.readahead_mb));
}

static ssize_t predict_readahead_store(struct kobject *kobj,
				       struct kobj_attribute *attr,
				       const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value < 4 || value > 128)
		return -ERANGE;
	mutex_lock(&lipton_core_lock);
	predict_cfg.readahead_mb = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t predict_activity_store(struct kobject *kobj,
				      struct kobj_attribute *attr,
				      const char *buf, size_t count)
{
	enum predict_activity activity;

	if (sysfs_streq(buf, "idle"))
		activity = PREDICT_AGENT_IDLE;
	else if (sysfs_streq(buf, "learning"))
		activity = PREDICT_AGENT_LEARNING;
	else if (sysfs_streq(buf, "prefetching"))
		activity = PREDICT_AGENT_PREFETCHING;
	else if (sysfs_streq(buf, "limited"))
		activity = PREDICT_AGENT_LIMITED;
	else
		return -EINVAL;

	mutex_lock(&lipton_core_lock);
	predict_cfg.activity = activity;
	predict_cfg.heartbeat = jiffies;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t predict_budget_show(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	bool allowed;
	u32 budget;
	const char *reason;

	mutex_lock(&lipton_core_lock);
	allowed = predict_cfg.allowed;
	budget = predict_cfg.budget_mb;
	reason = predict_cfg.budget_reason;
	mutex_unlock(&lipton_core_lock);
	return sysfs_emit(buf, "allowed=%u\nmax_read_mb=%u\nreason=%s\n",
			  allowed ? 1U : 0U, budget,
			  reason ? reason : "unknown");
}

static ssize_t predict_readback_show(struct kobject *kobj,
				     struct kobj_attribute *attr, char *buf)
{
	enum predict_activity activity;
	unsigned long age = 0, heartbeat;
	bool allowed;
	u32 budget;
	const char *reason;

	mutex_lock(&lipton_core_lock);
	activity = predict_cfg.activity;
	heartbeat = predict_cfg.heartbeat;
	allowed = predict_cfg.allowed;
	budget = predict_cfg.budget_mb;
	reason = predict_cfg.budget_reason;
	if (heartbeat && time_before(heartbeat, jiffies))
		age = jiffies_to_msecs(jiffies - heartbeat);
	mutex_unlock(&lipton_core_lock);
	return sysfs_emit(buf,
			  "allowed=%u\nbudget_mb=%u\nbudget_reason=%s\nagent=%s\nheartbeat_age_ms=%lu\nagent_ttl_ms=%u\n",
			  allowed ? 1U : 0U, budget,
			  reason ? reason : "unknown",
			  predict_agent_name(activity), age,
			  PREDICT_AGENT_TTL_MS);
}

static ssize_t predict_reset_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value != 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_predict_reset_config_locked();
	lipton_predict_restore_locked();
	lipton_predict_feature.enabled = false;
	lipton_feature_set(&lipton_predict_feature, LIPTON_DISABLED,
			   "reset", 0);
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

void lipton_predict_reset_config_locked(void)
{
	predict_cfg.readahead_mb = PREDICT_DEFAULT_READAHEAD_MB;
	lipton_predict_restore_locked();
}

static struct kobj_attribute predict_enabled_attr =
	__ATTR(enabled, 0600, predict_enabled_show, predict_enabled_store);
static struct kobj_attribute predict_state_attr =
	__ATTR(state, 0400, predict_state_show, NULL);
static struct kobj_attribute predict_readahead_attr =
	__ATTR(readahead_mb, 0600, predict_readahead_show,
	       predict_readahead_store);
static struct kobj_attribute predict_activity_attr =
	__ATTR(activity, 0200, NULL, predict_activity_store);
static struct kobj_attribute predict_budget_attr =
	__ATTR(budget, 0400, predict_budget_show, NULL);
static struct kobj_attribute predict_readback_attr =
	__ATTR(readback, 0400, predict_readback_show, NULL);
static struct kobj_attribute predict_reset_attr =
	__ATTR(reset, 0200, NULL, predict_reset_store);

static struct attribute *predict_attrs[] = {
	&predict_enabled_attr.attr,
	&predict_state_attr.attr,
	&predict_readahead_attr.attr,
	&predict_activity_attr.attr,
	&predict_budget_attr.attr,
	&predict_readback_attr.attr,
	&predict_reset_attr.attr,
	NULL,
};

static const struct attribute_group predict_group = {
	.attrs = predict_attrs,
};

int lipton_predict_init(void)
{
	struct kobject *kobj = kobject_create_and_add("predict",
						      lipton_root_kobject());
	if (!kobj)
		return -ENOMEM;
	return sysfs_create_group(kobj, &predict_group);
}
