// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lipton Dynamic KMI — Non-invasive binary-compatible symbol shims
 *
 * Provides exact AAPCS64 callable symbols for modules compiled against custom
 * or test ROM kernels that enabled CONFIG_USER_NS=y (out-of-line make_kuid /
 * from_kuid*) or custom DRM boost helpers (cpu_boost_kick), while keeping
 * CONFIG_USER_NS=n in LiptonKernel so all 15,811+ GKI symbol CRCs stay 100%
 * intact.
 */

#include <linux/types.h>
#include <linux/compiler.h>
#include <linux/export.h>

struct user_namespace;

#ifndef CONFIG_USER_NS
typedef struct {
	uid_t val;
} kuid_t;

typedef struct {
	gid_t val;
} kgid_t;

extern int overflowuid;
extern int overflowgid;

kuid_t make_kuid(struct user_namespace *ns, uid_t uid)
{
	(void)ns;
	return (kuid_t){ .val = uid };
}
EXPORT_SYMBOL(make_kuid);

kgid_t make_kgid(struct user_namespace *ns, gid_t gid)
{
	(void)ns;
	return (kgid_t){ .val = gid };
}
EXPORT_SYMBOL(make_kgid);

uid_t from_kuid(struct user_namespace *targ, kuid_t kuid)
{
	(void)targ;
	return kuid.val;
}
EXPORT_SYMBOL(from_kuid);

gid_t from_kgid(struct user_namespace *targ, kgid_t kgid)
{
	(void)targ;
	return kgid.val;
}
EXPORT_SYMBOL(from_kgid);

uid_t from_kuid_munged(struct user_namespace *targ, kuid_t kuid)
{
	(void)targ;
	return kuid.val == (uid_t)-1 ? (uid_t)overflowuid : kuid.val;
}
EXPORT_SYMBOL(from_kuid_munged);

gid_t from_kgid_munged(struct user_namespace *targ, kgid_t kgid)
{
	(void)targ;
	return kgid.val == (gid_t)-1 ? (gid_t)overflowgid : kgid.val;
}
EXPORT_SYMBOL(from_kgid_munged);
#endif /* !CONFIG_USER_NS */

void cpu_boost_kick(unsigned int duration_ms)
{
	(void)duration_ms;
}
EXPORT_SYMBOL(cpu_boost_kick);
