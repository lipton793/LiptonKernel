/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_LIPTON_STEALTH_H
#define _LINUX_LIPTON_STEALTH_H

#include <linux/types.h>
#include <linux/compiler.h>

struct seq_file;
struct vm_area_struct;
struct vfsmount;
struct super_block;
struct file;
struct new_utsname;
struct kernfs_node;
struct sock;
struct path;
struct kstatfs;
struct kobject;
struct task_struct;
struct cred;
struct mnt_namespace;

/* 10 complementary kernel-level root-hiding / anti-detection methods */
#define LIPTON_STEALTH_BOOTLOADER	BIT(0) /* /proc/cmdline & /proc/bootconfig */
#define LIPTON_STEALTH_MAPS		BIT(1) /* /proc/<pid>/maps & smaps */
#define LIPTON_STEALTH_MOUNTS		BIT(2) /* /proc/<pid>/mounts, mountinfo, mountstats */
#define LIPTON_STEALTH_FDS		BIT(3) /* /proc/<pid>/fd & fdinfo */
#define LIPTON_STEALTH_UNAME_TAINT	BIT(4) /* uname, /proc/version, /proc/sys/kernel/tainted */
#define LIPTON_STEALTH_SELINUX		BIT(5) /* /sys/fs/selinux/enforce & policy */
#define LIPTON_STEALTH_SYSFS_SYMS	BIT(6) /* /proc/kallsyms, /proc/modules, /sys/kernel/lipton, /sys/module, pstore */
#define LIPTON_STEALTH_DMESG		BIT(7) /* syslog() / dmesg / /dev/kmsg */
#define LIPTON_STEALTH_NET_UNIX		BIT(8) /* /proc/net/unix abstract & path sockets */
#define LIPTON_STEALTH_VFS_STATFS	BIT(9) /* direct VFS root paths, overlayfs statfs, TracerPid */
#define LIPTON_STEALTH_ALL		0x3FFu
#define LIPTON_STEALTH_COUNT		10

/* Direct LiptonKernel <-> LiptonManager rootless IPC magic & commands */
#define LIPTON_IPC_MAGIC1		0x4C504E4B /* "LPNK" */
#define LIPTON_IPC_MAGIC2		0x4B554B49 /* "KUKI" */
#define LIPTON_IPC_PROTO_VER		2

#define LIPTON_IPC_CMD_PING		1
#define LIPTON_IPC_CMD_SNAPSHOT		2
#define LIPTON_IPC_CMD_SYSFS_READ	3
#define LIPTON_IPC_CMD_SYSFS_WRITE	4
#define LIPTON_IPC_CMD_HELPER_ELEVATE	5

struct lipton_ipc_req {
	__u32 version;
	__u32 cmd;
	__u64 in_ptr;
	__u32 in_len;
	__u32 out_cap;
	__u64 out_ptr;
	__u32 out_len;
	__s32 status;
};

#ifdef CONFIG_LIPTON_PUBLIC
bool lipton_stealth_should_hide(void);
bool lipton_stealth_enabled(u32 bit);
void lipton_stealth_hit(u32 idx);

/* Method 1: Bootloader & Verified Boot /proc/cmdline + /proc/bootconfig */
bool lipton_stealth_cmdline_show(struct seq_file *m, const char *cmdline);
bool lipton_stealth_bootconfig_show(struct seq_file *m, const char *bootcfg);

/* Method 2: /proc/<pid>/maps & smaps */
bool lipton_stealth_hide_vma(struct vm_area_struct *vma);

/* Method 3: /proc/<pid>/mounts, mountinfo, mountstats + auto-umount + gapless peer IDs */
bool lipton_stealth_hide_mount(const char *devname, struct vfsmount *mnt,
			       struct super_block *sb);
void lipton_stealth_on_setresuid(uid_t old_uid, uid_t new_uid);
void lipton_stealth_umount_app_modules(void);
int lipton_stealth_remap_peer_id(struct mnt_namespace *ns, int raw_id);

/* Method 4: /proc/<pid>/fd */
bool lipton_stealth_hide_file(struct file *f);

/* Method 5: uname / /proc/version / osrelease / version / tainted */
void lipton_stealth_spoof_utsname(struct new_utsname *uts);
void lipton_stealth_spoof_uts_sysctl(const char *procname, char *buf, size_t size);
bool lipton_stealth_version_show(struct seq_file *m);
bool lipton_stealth_hide_taint(void);

/* Method 6: SELinux enforce, policy & context anti-probe */
bool lipton_stealth_force_enforcing(void);
bool lipton_stealth_block_selinux_policy(void);
bool lipton_stealth_block_selinux_ctx(const char *buf, size_t size);

/* Method 7: kallsyms, modules, kernfs, misc (/sys/kernel/lipton, /sys/module, pstore, /proc/misc) */
bool lipton_stealth_hide_sym(const char *symname, const char *modname);
bool lipton_stealth_hide_module(const char *modname);
bool lipton_stealth_hide_kernfs(struct kernfs_node *parent, const char *name);
bool lipton_stealth_hide_misc(const char *name);

/* Method 8: dmesg / syslog / /dev/kmsg */
bool lipton_stealth_block_dmesg(void);

/* Method 9: /proc/net/unix */
bool lipton_stealth_hide_unix(struct sock *s);

/* Method 10: VFS path cloak, dirent cloak, OverlayFS statfs normalization, TracerPid */
bool lipton_stealth_hide_vfs_path(const char *pathname);
bool lipton_stealth_hide_dirent(const char *name, int namlen);
void lipton_stealth_fix_statfs(const struct path *path, struct kstatfs *buf);
bool lipton_stealth_hide_tracer(struct task_struct *task, pid_t tpid);

/* Init & IPC */
int lipton_stealth_sysfs_init(struct kobject *parent);
long lipton_ipc_dispatch(unsigned int cmd, void __user *arg);
u32 lipton_ipc_verified_uid(void);
void lipton_selinux_elevate_cred(struct cred *cred);
const struct cred *lipton_ipc_enter_priv(struct cred **alloc_out);
void lipton_ipc_leave_priv(const struct cred *old_cred, struct cred *alloc_cred);
#else
static inline bool lipton_stealth_should_hide(void) { return false; }
static inline bool lipton_stealth_cmdline_show(struct seq_file *m, const char *c) { return false; }
static inline bool lipton_stealth_bootconfig_show(struct seq_file *m, const char *b) { return false; }
static inline bool lipton_stealth_hide_vma(struct vm_area_struct *vma) { return false; }
static inline bool lipton_stealth_hide_mount(const char *d, struct vfsmount *m, struct super_block *s) { return false; }
static inline void lipton_stealth_on_setresuid(uid_t o, uid_t n) {}
static inline int lipton_stealth_remap_peer_id(struct mnt_namespace *ns, int raw_id) { return raw_id; }
static inline bool lipton_stealth_hide_file(struct file *f) { return false; }
static inline void lipton_stealth_spoof_utsname(struct new_utsname *uts) {}
static inline void lipton_stealth_spoof_uts_sysctl(const char *p, char *b, size_t s) {}
static inline bool lipton_stealth_version_show(struct seq_file *m) { return false; }
static inline bool lipton_stealth_hide_taint(void) { return false; }
static inline bool lipton_stealth_force_enforcing(void) { return false; }
static inline bool lipton_stealth_block_selinux_policy(void) { return false; }
static inline bool lipton_stealth_block_selinux_ctx(const char *b, size_t s) { return false; }
static inline bool lipton_stealth_hide_sym(const char *s, const char *m) { return false; }
static inline bool lipton_stealth_hide_module(const char *m) { return false; }
static inline bool lipton_stealth_hide_kernfs(struct kernfs_node *p, const char *n) { return false; }
static inline bool lipton_stealth_hide_misc(const char *n) { return false; }
static inline bool lipton_stealth_block_dmesg(void) { return false; }
static inline bool lipton_stealth_hide_unix(struct sock *s) { return false; }
static inline bool lipton_stealth_hide_vfs_path(const char *p) { return false; }
static inline bool lipton_stealth_hide_dirent(const char *n, int l) { return false; }
static inline void lipton_stealth_fix_statfs(const struct path *p, struct kstatfs *b) {}
static inline bool lipton_stealth_hide_tracer(struct task_struct *t, pid_t tp) { return false; }
static inline int lipton_stealth_sysfs_init(struct kobject *p) { return 0; }
static inline long lipton_ipc_dispatch(unsigned int c, void __user *a) { return -EPERM; }
static inline u32 lipton_ipc_verified_uid(void) { return 0; }
#endif

#endif /* _LINUX_LIPTON_STEALTH_H */
