// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lipton Sustain Engine - thermal-aware stock frequency headroom.
 *
 * Thresholds are derived from each CPU/GPU thermal zone's own lowest
 * passive/hot/critical trip and stay below it.  After a sustained warm
 * interval, a standard cpufreq freq_qos maximum-frequency request is added.
 * The request can only tighten the effective maximum; vendor thermal cooling
 * and platform frequency limits remain in the same min() arbitration and
 * always win.  No OPP, voltage, trip or cooling-device property is changed.
 */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/cpumask.h>
#include <linux/cpufreq.h>
#include <linux/pm_qos.h>
#include <linux/thermal.h>
#include <linux/jiffies.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/string.h>

#include "lipton_internal.h"

#define SUSTAIN_MAX_ZONES 24
#define SUSTAIN_MAX_POLICIES 16
#define SUSTAIN_RELEASE_HYST_C 3

struct sustain_policy {
	struct cpufreq_policy *policy;
	struct freq_qos_request request;
	bool request_added;
	u32 requested_cap_khz;
	s32 effective_max_khz;
};

struct sustain_config {
	u32 warm_cap_percent;
	u32 hot_cap_percent;
	u32 warm_margin_c;
	u32 hot_margin_c;
	u32 enter_ms;
	u32 exit_ms;
};

struct sustain_runtime {
	struct sustain_policy policies[SUSTAIN_MAX_POLICIES];
	unsigned int npolicies;
	unsigned long next_bind;
	int level; /* 0 none, 1 warm cap, 2 hot cap */
	unsigned long warm_since;
	unsigned long hot_since;
	unsigned long cool_since;
	char zone_name[LIPTON_THERMAL_NAME_LEN];
	int zone_temp_mc;
	int zone_base_mc;
	int zone_warm_mc;
	int zone_hot_mc;
	unsigned int zones_seen;
	unsigned int zones_relevant;
};

static struct sustain_config sustain_cfg = {
	.warm_cap_percent = 80,
	.hot_cap_percent = 60,
	.warm_margin_c = 15,
	.hot_margin_c = 6,
	.enter_ms = 3000,
	.exit_ms = 5000,
};
static struct sustain_runtime sustain;

static bool sustain_zone_relevant(const char *name)
{
	static const char *const prefixes[] = {
		"cpu", "cpuss", "gpu", "gpuss", "soc", "apc",
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(prefixes); i++)
		if (!strncasecmp(name, prefixes[i], strlen(prefixes[i])))
			return true;
	return false;
}

static u32 sustain_cap_for(const struct cpufreq_policy *policy, u32 percent)
{
	u64 cap = (u64)policy->cpuinfo.max_freq * percent;

	cap = div_u64(cap, 100);
	cap = clamp_t(u64, cap, policy->cpuinfo.min_freq,
		      policy->cpuinfo.max_freq);
	return (u32)cap;
}

/* Bind one freq_qos max request per distinct online CPUFreq policy. */
static int sustain_bind_policies_locked(void)
{
	unsigned int cpu;
	int ret = 0;

	for_each_online_cpu(cpu) {
		struct cpufreq_policy *policy;
		struct sustain_policy *sp;
		bool duplicate = false;
		unsigned int i;

		policy = cpufreq_cpu_get(cpu);
		if (!policy)
			continue;
		for (i = 0; i < sustain.npolicies; i++) {
			if (sustain.policies[i].policy == policy ||
			    sustain.policies[i].policy->cpu == policy->cpu) {
				duplicate = true;
				break;
			}
		}
		if (duplicate || sustain.npolicies >= SUSTAIN_MAX_POLICIES) {
			cpufreq_cpu_put(policy);
			continue;
		}
		sp = &sustain.policies[sustain.npolicies];
		ret = freq_qos_add_request(&policy->constraints, &sp->request,
					   FREQ_QOS_MAX,
					   FREQ_QOS_MAX_DEFAULT_VALUE);
		if (ret < 0) {
			cpufreq_cpu_put(policy);
			continue;
		}
		sp->policy = policy;
		sp->request_added = true;
		sp->requested_cap_khz = 0;
		sp->effective_max_khz =
			freq_qos_read_value(&policy->constraints, FREQ_QOS_MAX);
		sustain.npolicies++;
		ret = 0;
	}
	return sustain.npolicies ? 0 : (ret ?: -ENODEV);
}

static int sustain_set_cap_locked(u32 percent, int *strict_count,
				  int *effective_count)
{
	unsigned int i;
	int active = 0, platform_stricter = 0;

	for (i = 0; i < sustain.npolicies; i++) {
		struct sustain_policy *sp = &sustain.policies[i];
		u32 cap = sustain_cap_for(sp->policy, percent);
		s32 effective;
		int ret;

		ret = freq_qos_update_request(&sp->request, cap);
		if (ret < 0)
			return ret;
		effective = freq_qos_read_value(&sp->policy->constraints,
						FREQ_QOS_MAX);
		sp->requested_cap_khz = cap;
		sp->effective_max_khz = effective;
		if (effective >= (s32)cap)
			active++;
		else
			platform_stricter++;
	}
	if (strict_count)
		*strict_count = platform_stricter;
	if (effective_count)
		*effective_count = active;
	return 0;
}

static int sustain_release_cap_locked(void)
{
	unsigned int i;
	int ret, first_err = 0;

	for (i = 0; i < sustain.npolicies; i++) {
		struct sustain_policy *sp = &sustain.policies[i];

		ret = freq_qos_update_request(&sp->request,
					      FREQ_QOS_MAX_DEFAULT_VALUE);
		if (ret < 0 && !first_err)
			first_err = ret;
		sp->requested_cap_khz = 0;
		sp->effective_max_khz =
			freq_qos_read_value(&sp->policy->constraints,
					    FREQ_QOS_MAX);
	}
	return first_err;
}

void lipton_sustain_restore_locked(void)
{
	unsigned int i;

	if (sustain.npolicies) {
		sustain_release_cap_locked();
		for (i = 0; i < sustain.npolicies; i++) {
			struct sustain_policy *sp = &sustain.policies[i];

			if (sp->request_added) {
				freq_qos_remove_request(&sp->request);
				sp->request_added = false;
			}
			if (sp->policy) {
				cpufreq_cpu_put(sp->policy);
				sp->policy = NULL;
			}
		}
	}
	sustain.npolicies = 0;
	sustain.level = 0;
	sustain.warm_since = 0;
	sustain.hot_since = 0;
	sustain.cool_since = 0;
	sustain.next_bind = 0;
}

static bool sustain_collect_thermal(int *any_warm, int *any_hot,
				    int *any_warm_release)
{
	struct lipton_thermal_sample samples[SUSTAIN_MAX_ZONES];
	unsigned int count = 0, i;
	int best_score = INT_MIN;
	bool have_valid = false;

	*any_warm = 0;
	*any_hot = 0;
	*any_warm_release = 0;
	sustain.zones_seen = 0;
	sustain.zones_relevant = 0;

	if (lipton_thermal_snapshot(samples, SUSTAIN_MAX_ZONES, &count))
		return false;
	for (i = 0; i < count; i++) {
		struct lipton_thermal_sample *s = &samples[i];
		int base, warm_at, hot_at, release_at, score;

		if (!s->enabled || s->temp_mc == LIPTON_TEMP_INVALID)
			continue;
		sustain.zones_seen++;
		if (!sustain_zone_relevant(s->name))
			continue;
		sustain.zones_relevant++;
		base = 0;
		if (s->passive_mc)
			base = s->passive_mc;
		if (s->hot_mc && (!base || s->hot_mc < base))
			base = s->hot_mc;
		if (s->critical_mc && (!base || s->critical_mc < base))
			base = s->critical_mc;
		if (!base)
			continue;
		warm_at = base - (int)sustain_cfg.warm_margin_c * 1000;
		hot_at = base - (int)sustain_cfg.hot_margin_c * 1000;
		release_at = base -
			max_t(int, (int)sustain_cfg.warm_margin_c -
				     SUSTAIN_RELEASE_HYST_C, 1) * 1000;
		have_valid = true;
		if (s->temp_mc >= warm_at)
			*any_warm = 1;
		if (s->temp_mc >= hot_at)
			*any_hot = 1;
		if (s->temp_mc >= release_at)
			*any_warm_release = 1;
		score = s->temp_mc - warm_at;
		if (score > best_score) {
			best_score = score;
			strscpy(sustain.zone_name, s->name,
				sizeof(sustain.zone_name));
			sustain.zone_temp_mc = s->temp_mc;
			sustain.zone_base_mc = base;
			sustain.zone_warm_mc = warm_at;
			sustain.zone_hot_mc = hot_at;
		}
	}
	return have_valid;
}

bool lipton_sustain_tick(void)
{
	struct lipton_feature *feature = &lipton_sustain_feature;
	unsigned long now = jiffies;
	int any_warm = 0, any_hot = 0, any_warm_release = 0;
	int active = 0, strictly_limited = 0, ret;
	u32 percent = 0;
	const char *reason = "temperature_normal";
	enum lipton_state state = LIPTON_WAITING;

	if (!IS_ENABLED(CONFIG_LIPTON_SUSTAIN)) {
		lipton_sustain_restore_locked();
		lipton_feature_set(feature, LIPTON_UNAVAILABLE, "not_compiled", 0);
		return false;
	}
	if (!feature->enabled) {
		lipton_sustain_restore_locked();
		lipton_feature_set(feature, LIPTON_DISABLED, "disabled", 0);
		return false;
	}

	if (!sustain.npolicies &&
	    (!sustain.next_bind || time_after_eq(now, sustain.next_bind))) {
		sustain_bind_policies_locked();
		if (!sustain.npolicies)
			sustain.next_bind = now + 5 * HZ;
	}
	if (!sustain.npolicies) {
		sustain.level = 0;
		lipton_feature_set(feature, LIPTON_UNAVAILABLE,
				   "cpufreq_unavailable", 0);
		return false;
	}

	if (!sustain_collect_thermal(&any_warm, &any_hot,
				     &any_warm_release)) {
		ret = sustain_release_cap_locked();
		sustain.level = 0;
		sustain.warm_since = 0;
		sustain.hot_since = 0;
		sustain.cool_since = 0;
		if (ret)
			lipton_feature_set(feature, LIPTON_ERROR,
					   "restore_failed", ret);
		else
			lipton_feature_set(feature, LIPTON_UNAVAILABLE,
					   sustain.zones_relevant ?
					   "thermal_trip_unavailable" :
					   "thermal_zone_unavailable", 0);
		return false;
	}

	if (sustain.level == 0) {
		sustain.cool_since = 0;
		if (any_warm) {
			if (!sustain.warm_since)
				sustain.warm_since = now;
			if (time_after_eq(now, sustain.warm_since +
					  msecs_to_jiffies(sustain_cfg.enter_ms))) {
				sustain.level = any_hot ? 2 : 1;
				sustain.warm_since = 0;
			}
		} else {
			sustain.warm_since = 0;
		}
	} else {
		sustain.warm_since = 0;
		if (!any_warm_release) {
			if (!sustain.cool_since)
				sustain.cool_since = now;
			if (time_after_eq(now, sustain.cool_since +
					  msecs_to_jiffies(sustain_cfg.exit_ms))) {
				ret = sustain_release_cap_locked();
				if (ret) {
					lipton_feature_set(feature, LIPTON_ERROR,
							   "restore_failed", ret);
					return false;
				}
				sustain.level = 0;
				sustain.cool_since = 0;
			}
		} else {
			sustain.cool_since = 0;
			if (any_hot)
				sustain.level = 2;
			else
				sustain.level = 1;
		}
	}

	if (sustain.level > 0) {
		percent = sustain.level == 2 ? sustain_cfg.hot_cap_percent :
					      sustain_cfg.warm_cap_percent;
		ret = sustain_set_cap_locked(percent, &strictly_limited,
					     &active);
		if (ret) {
			lipton_feature_set(feature, LIPTON_ERROR,
					   "apply_failed", ret);
		} else if (active) {
			state = LIPTON_ACTIVE;
			reason = sustain.level == 2 ? "hot_thermal_budget" :
						      "warm_thermal_budget";
		} else if (strictly_limited) {
			state = LIPTON_LIMITED;
			reason = "platform_or_thermal_stricter";
		} else {
			state = LIPTON_WAITING;
			reason = "no_effective_cap";
		}
		lipton_feature_set(feature, state, reason, ret);
		return state == LIPTON_ACTIVE || state == LIPTON_LIMITED;
	}

	if (any_warm)
		reason = "warming";
	lipton_feature_set(feature, LIPTON_WAITING, reason, 0);
	return false;
}

/* -------------------------- sysfs attributes ---------------------------- */

static ssize_t sustain_enabled_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n",
			  READ_ONCE(lipton_sustain_feature.enabled) ? 1U : 0U);
}

static ssize_t sustain_enabled_store(struct kobject *kobj,
				     struct kobj_attribute *attr,
				     const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value > 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_sustain_feature.enabled = value;
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

static ssize_t sustain_state_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	enum lipton_state state;

	mutex_lock(&lipton_core_lock);
	state = lipton_sustain_feature.state;
	mutex_unlock(&lipton_core_lock);
	return sysfs_emit(buf, "%s\n", lipton_state_name(state));
}

static ssize_t sustain_cfg_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf,
				u32 value)
{
	return sysfs_emit(buf, "%u\n", value);
}

#define SUSTAIN_CFG_ATTR(name, field, min, max)				\
static ssize_t sustain_##name##_show(struct kobject *kobj,		\
				     struct kobj_attribute *attr, char *buf)	\
{									\
	return sustain_cfg_show(kobj, attr, buf,				\
				READ_ONCE(sustain_cfg.field));			\
}									\
static ssize_t sustain_##name##_store(struct kobject *kobj,		\
				      struct kobj_attribute *attr,	\
				      const char *buf, size_t count)	\
{									\
	u32 value;							\
	int ret = kstrtou32(buf, 10, &value);				\
	if (ret || value < (min) || value > (max))			\
		return -ERANGE;						\
	mutex_lock(&lipton_core_lock);					\
	sustain_cfg.field = value;					\
	mutex_unlock(&lipton_core_lock);				\
	lipton_core_sync();						\
	return count;							\
}

SUSTAIN_CFG_ATTR(enter_ms, enter_ms, 500, 15000)
SUSTAIN_CFG_ATTR(exit_ms, exit_ms, 500, 30000)

static int sustain_validate_relations_locked(void)
{
	if (sustain_cfg.hot_cap_percent >= sustain_cfg.warm_cap_percent)
		return -ERANGE;
	if (sustain_cfg.hot_margin_c >= sustain_cfg.warm_margin_c)
		return -ERANGE;
	return 0;
}

#define SUSTAIN_CFG_SHOW(name, field)					\
static ssize_t sustain_##name##_show(struct kobject *kobj,		\
				     struct kobj_attribute *attr, char *buf)	\
{									\
	return sustain_cfg_show(kobj, attr, buf,			\
				READ_ONCE(sustain_cfg.field));		\
}

SUSTAIN_CFG_SHOW(warm_cap_percent, warm_cap_percent)
SUSTAIN_CFG_SHOW(hot_cap_percent, hot_cap_percent)
SUSTAIN_CFG_SHOW(warm_margin_c, warm_margin_c)
SUSTAIN_CFG_SHOW(hot_margin_c, hot_margin_c)

/* Re-check cross-field constraints after each write; rollback on failure. */
#define SUSTAIN_CFG_STORE(name, field, min, max)				\
static ssize_t sustain_##name##_store_checked(struct kobject *kobj,	\
				      struct kobj_attribute *attr,	\
				      const char *buf, size_t count)	\
{									\
	u32 value, old;							\
	int ret = kstrtou32(buf, 10, &value);				\
	if (ret || value < (min) || value > (max))			\
		return -ERANGE;						\
	mutex_lock(&lipton_core_lock);					\
	old = sustain_cfg.field;					\
	sustain_cfg.field = value;					\
	ret = sustain_validate_relations_locked();			\
	if (ret) {							\
		sustain_cfg.field = old;				\
		mutex_unlock(&lipton_core_lock);			\
		return ret;						\
	}								\
	mutex_unlock(&lipton_core_lock);				\
	lipton_core_sync();						\
	return count;							\
}

SUSTAIN_CFG_STORE(warm_cap_percent, warm_cap_percent, 50, 95)
SUSTAIN_CFG_STORE(hot_cap_percent, hot_cap_percent, 30, 90)
SUSTAIN_CFG_STORE(warm_margin_c, warm_margin_c, 5, 30)
SUSTAIN_CFG_STORE(hot_margin_c, hot_margin_c, 2, 25)

static ssize_t sustain_readback_show(struct kobject *kobj,
				     struct kobj_attribute *attr, char *buf)
{
	ssize_t size = PAGE_SIZE;
	unsigned int i;
	int off = 0;

	mutex_lock(&lipton_core_lock);
	off += scnprintf(buf + off, size - off,
			 "zone=%s\ntemp_mc=%d\nbase_trip_mc=%d\nwarm_threshold_mc=%d\nhot_threshold_mc=%d\nlevel=%d\nzones_seen=%u\nzones_relevant=%u\nwarm_pending_ms=%lu\ncool_pending_ms=%lu\n",
			 sustain.zone_name[0] ? sustain.zone_name : "none",
			 sustain.zone_temp_mc, sustain.zone_base_mc,
			 sustain.zone_warm_mc, sustain.zone_hot_mc,
			 sustain.level, sustain.zones_seen,
			 sustain.zones_relevant,
			 sustain.warm_since ?
			 jiffies_to_msecs(jiffies - sustain.warm_since) : 0,
			 sustain.cool_since ?
			 jiffies_to_msecs(jiffies - sustain.cool_since) : 0);
	for (i = 0; i < sustain.npolicies; i++) {
		const struct sustain_policy *sp = &sustain.policies[i];

		off += scnprintf(buf + off, size - off,
				 "policy.cpu=%u\npolicy.min_freq_khz=%u\npolicy.max_freq_khz=%u\npolicy.requested_cap_khz=%u\npolicy.effective_max_khz=%d\n",
				 sp->policy->cpu,
				 sp->policy->cpuinfo.min_freq,
				 sp->policy->cpuinfo.max_freq,
				 sp->requested_cap_khz,
				 sp->effective_max_khz);
	}
	mutex_unlock(&lipton_core_lock);
	return off;
}

static ssize_t sustain_reset_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	u32 value;
	int ret = kstrtou32(buf, 10, &value);

	if (ret || value != 1)
		return -EINVAL;
	mutex_lock(&lipton_core_lock);
	lipton_sustain_reset_config_locked();
	lipton_sustain_restore_locked();
	lipton_sustain_feature.enabled = false;
	lipton_feature_set(&lipton_sustain_feature, LIPTON_DISABLED,
			   "reset", 0);
	mutex_unlock(&lipton_core_lock);
	lipton_core_sync();
	return count;
}

void lipton_sustain_reset_config_locked(void)
{
	sustain_cfg.warm_cap_percent = 80;
	sustain_cfg.hot_cap_percent = 60;
	sustain_cfg.warm_margin_c = 15;
	sustain_cfg.hot_margin_c = 6;
	sustain_cfg.enter_ms = 3000;
	sustain_cfg.exit_ms = 5000;
	lipton_sustain_restore_locked();
}

static struct kobj_attribute sustain_enabled_attr =
	__ATTR(enabled, 0600, sustain_enabled_show, sustain_enabled_store);
static struct kobj_attribute sustain_state_attr =
	__ATTR(state, 0400, sustain_state_show, NULL);
static struct kobj_attribute sustain_warm_cap_attr =
	__ATTR(warm_cap_percent, 0600, sustain_warm_cap_percent_show,
	       sustain_warm_cap_percent_store_checked);
static struct kobj_attribute sustain_hot_cap_attr =
	__ATTR(hot_cap_percent, 0600, sustain_hot_cap_percent_show,
	       sustain_hot_cap_percent_store_checked);
static struct kobj_attribute sustain_warm_margin_attr =
	__ATTR(warm_margin_c, 0600, sustain_warm_margin_c_show,
	       sustain_warm_margin_c_store_checked);
static struct kobj_attribute sustain_hot_margin_attr =
	__ATTR(hot_margin_c, 0600, sustain_hot_margin_c_show,
	       sustain_hot_margin_c_store_checked);
static struct kobj_attribute sustain_enter_attr =
	__ATTR(enter_ms, 0600, sustain_enter_ms_show, sustain_enter_ms_store);
static struct kobj_attribute sustain_exit_attr =
	__ATTR(exit_ms, 0600, sustain_exit_ms_show, sustain_exit_ms_store);
static struct kobj_attribute sustain_readback_attr =
	__ATTR(readback, 0400, sustain_readback_show, NULL);
static struct kobj_attribute sustain_reset_attr =
	__ATTR(reset, 0200, NULL, sustain_reset_store);

static struct attribute *sustain_attrs[] = {
	&sustain_enabled_attr.attr,
	&sustain_state_attr.attr,
	&sustain_warm_cap_attr.attr,
	&sustain_hot_cap_attr.attr,
	&sustain_warm_margin_attr.attr,
	&sustain_hot_margin_attr.attr,
	&sustain_enter_attr.attr,
	&sustain_exit_attr.attr,
	&sustain_readback_attr.attr,
	&sustain_reset_attr.attr,
	NULL,
};

static const struct attribute_group sustain_group = {
	.attrs = sustain_attrs,
};

int lipton_sustain_init(void)
{
	struct kobject *kobj = kobject_create_and_add("sustain",
						      lipton_root_kobject());
	if (!kobj)
		return -ENOMEM;
	return sysfs_create_group(kobj, &sustain_group);
}
