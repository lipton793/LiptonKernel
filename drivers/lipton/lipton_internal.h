/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LIPTON_INTERNAL_H
#define _LIPTON_INTERNAL_H

#include <linux/types.h>
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/lipton_kernel.h>

#define LIPTON_PROTOCOL_VERSION 1

#define LIPTON_CAP_FRAMEGUARD	BIT(0)
#define LIPTON_CAP_CONTINUITY	BIT(1)
#define LIPTON_CAP_PREDICT	BIT(2)
#define LIPTON_CAP_SUSTAIN	BIT(3)
#define LIPTON_CAP_STORAGE	BIT(4)
#define LIPTON_CAP_IMAGEDRIVE	BIT(5)
#define LIPTON_CAP_PANIC	BIT(6)
#define LIPTON_CAP_STEALTH	BIT(7)
#define LIPTON_CAP_DIRECT_IPC	BIT(8)

enum lipton_state {
	LIPTON_DISABLED = 0,
	LIPTON_WAITING,
	LIPTON_ACTIVE,
	LIPTON_LIMITED,
	LIPTON_UNAVAILABLE,
	LIPTON_ERROR,
};

enum lipton_cg_role {
	LIPTON_CG_TOP_APP = 0,
	LIPTON_CG_FOREGROUND,
	LIPTON_CG_BACKGROUND,
	LIPTON_CG_ROLES
};

struct cgroup;

struct lipton_feature {
	const char *name;
	bool enabled;
	enum lipton_state state;
	const char *reason;
	int err;
	unsigned long updated;
};

struct lipton_psi_snapshot {
	bool available;
	bool cpu;
	bool mem;
	bool mem_full;
	bool io;
	u64 cpu_events;
	u64 mem_events;
	u64 mem_full_events;
	u64 io_events;
};

extern struct mutex lipton_core_lock;
extern struct lipton_psi_snapshot lipton_psi;
extern struct lipton_feature lipton_fg_feature;
extern struct lipton_feature lipton_cont_feature;
extern struct lipton_feature lipton_sustain_feature;
extern struct lipton_feature lipton_storage_feature;
extern struct lipton_feature lipton_predict_feature;

const char *lipton_state_name(enum lipton_state state);
void lipton_feature_set(struct lipton_feature *f, enum lipton_state state,
			const char *reason, int err);
struct kobject *lipton_root_kobject(void);

/* All helpers below require lipton_core_lock held in kthread/sysfs context. */
struct cgroup *lipton_cgroup_get_locked(enum lipton_cg_role role);
struct cgroup *lipton_cgroup_peek_locked(enum lipton_cg_role role);
bool lipton_cgroup_populated_locked(enum lipton_cg_role role);
bool lipton_interactive_populated_locked(void);

/* Wake the coordinator and wait for one complete policy pass. */
void lipton_core_sync(void);

int lipton_frameguard_init(void);
void lipton_frameguard_tick(bool sustain_active);
void lipton_frameguard_restore_locked(void);
void lipton_frameguard_reset_config_locked(void);

int lipton_continuity_init(void);
void lipton_continuity_tick(void);
void lipton_continuity_restore_locked(void);
void lipton_continuity_reset_config_locked(void);

int lipton_predict_init(void);
void lipton_predict_tick(bool sustain_active);
void lipton_predict_restore_locked(void);
void lipton_predict_reset_config_locked(void);

int lipton_sustain_init(void);
bool lipton_sustain_tick(void);
void lipton_sustain_restore_locked(void);
void lipton_sustain_reset_config_locked(void);

int lipton_panic_init(void);

int lipton_storage_init(void);
void lipton_storage_tick(void);
void lipton_storage_restore_locked(void);
void lipton_storage_reset_config_locked(void);

#endif /* _LIPTON_INTERNAL_H */
