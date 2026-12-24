/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Internal helpers for the built-in LiptonKernel public feature suite.
 *
 * These hooks are intentionally not exported to loadable modules.  They only
 * manipulate existing kernel policy objects through their native interfaces.
 */
#ifndef _LINUX_LIPTON_KERNEL_H
#define _LINUX_LIPTON_KERNEL_H

#include <linux/types.h>
#include <linux/limits.h>

struct cgroup;
struct cgroup_subsys;
struct mem_cgroup;
struct task_struct;

#define LIPTON_THERMAL_NAME_LEN 24
#define LIPTON_THERMAL_NO_TRIP 0
#define LIPTON_TEMP_INVALID INT_MIN

struct lipton_io_limit {
	u64 rbps;
	u64 wbps;
	u32 riops;
	u32 wiops;
};

struct lipton_thermal_sample {
	char name[LIPTON_THERMAL_NAME_LEN];
	int temp_mc;
	int passive_mc;
	int hot_mc;
	int critical_mc;
	bool enabled;
};

#ifdef CONFIG_LIPTON_PUBLIC

/* kernel/cgroup/cgroup.c: hierarchy-aware Android cgroup lookup/telemetry. */
struct cgroup *lipton_cgroup_get_child(struct cgroup_subsys *ss,
					const char *name);
bool lipton_cgroup_has_tasks(struct cgroup *cgrp);

/* kernel/sched/core.c: cpu cgroup utilisation clamping (v1 or v2 hierarchy). */
int lipton_cgroup_uclamp_get(struct cgroup *cgrp, bool is_min,
			     u32 *util, u32 *pct, u32 *effective);
int lipton_cgroup_uclamp_set(struct cgroup *cgrp, bool is_min,
			     u32 util, u32 pct);

/* mm/memcontrol.c: memory.low protection and workingset refault telemetry. */
int lipton_cgroup_memory_get(struct cgroup *cgrp, u64 *usage, u64 *low,
			     u64 *refault_file);
int lipton_cgroup_memory_set_low(struct cgroup *cgrp, u64 low,
				 u64 *readback);
bool lipton_memcg_is_available(void);
struct mem_cgroup *lipton_memcg_get_from_task(struct task_struct *task);
void lipton_memcg_put(struct mem_cgroup *memcg);
int lipton_memcg_get_info(struct mem_cgroup *memcg, u64 *usage, u64 *low,
			  u64 *refault_file);
int lipton_memcg_set_low(struct mem_cgroup *memcg, u64 low,
			 u64 *readback);

/* block/blk-throttle.c: prepare/apply per-blkcg-device maximum limits. */
int lipton_cgroup_io_limit_get(struct cgroup *cgrp, u32 major, u32 minor,
			       struct lipton_io_limit *limit);
int lipton_cgroup_io_limit_set(struct cgroup *cgrp, u32 major, u32 minor,
			       const struct lipton_io_limit *limit,
			       struct lipton_io_limit *readback);

/* drivers/thermal/thermal_helpers.c: snapshot registered thermal zones. */
int lipton_thermal_snapshot(struct lipton_thermal_sample *samples,
			    unsigned int max, unsigned int *count);

#endif /* CONFIG_LIPTON_PUBLIC */

#ifdef CONFIG_LIPTON_USB_IMAGEDRIVE
void lipton_usb_stat_read(u64 bytes);
void lipton_usb_stat_write(u64 bytes);
void lipton_usb_stat_error(void);
void lipton_usb_stat_reset(void);
#else
static inline void lipton_usb_stat_read(u64 bytes) { }
static inline void lipton_usb_stat_write(u64 bytes) { }
static inline void lipton_usb_stat_error(void) { }
static inline void lipton_usb_stat_reset(void) { }
#endif /* CONFIG_LIPTON_USB_IMAGEDRIVE */

#endif /* _LINUX_LIPTON_KERNEL_H */
