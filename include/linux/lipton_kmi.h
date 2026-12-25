/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_LIPTON_KMI_H
#define _LINUX_LIPTON_KMI_H

#include <linux/types.h>
#include <linux/kobject.h>

#define LIPTON_KMI_SYM_LEN	64

struct lipton_kmi_load_ctx {
	unsigned int exact_syms;
	unsigned int adapted_syms;
	unsigned int rejected_syms;
	bool modlayout_bad;
	u32 first_mod_crc;
	u32 first_kern_crc;
	char first_sym[LIPTON_KMI_SYM_LEN];
};

#ifdef CONFIG_LIPTON_DYNAMIC_KMI
bool lipton_kmi_adaptive_enabled(void);
void lipton_kmi_note_exact(struct lipton_kmi_load_ctx *ctx);
int lipton_kmi_on_mismatch(struct lipton_kmi_load_ctx *ctx,
			   const char *modname, const char *symname,
			   u32 mod_crc, u32 kern_crc, bool is_modlayout);
void lipton_kmi_finish_module(const char *modname,
			      const struct lipton_kmi_load_ctx *ctx,
			      int load_err);
int lipton_kmi_sysfs_init(struct kobject *parent);
#else
static inline bool lipton_kmi_adaptive_enabled(void)
{
	return false;
}
static inline void lipton_kmi_note_exact(struct lipton_kmi_load_ctx *ctx)
{
}
static inline int lipton_kmi_on_mismatch(struct lipton_kmi_load_ctx *ctx,
					 const char *modname,
					 const char *symname,
					 u32 mod_crc, u32 kern_crc,
					 bool is_modlayout)
{
	return 0;
}
static inline void lipton_kmi_finish_module(const char *modname,
					    const struct lipton_kmi_load_ctx *ctx,
					    int load_err)
{
}
static inline int lipton_kmi_sysfs_init(struct kobject *parent)
{
	return 0;
}
#endif /* CONFIG_LIPTON_DYNAMIC_KMI */

#endif /* _LINUX_LIPTON_KMI_H */
