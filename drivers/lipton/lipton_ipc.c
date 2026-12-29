// SPDX-License-Identifier: GPL-2.0-only
/*
 * LiptonKernel <-> LiptonManager Direct Rootless Kernel IPC
 *
 * Allows the cryptographically verified org.liptonkernel.manager application
 * (APK v2/v3 signing certificate pinned in kernel) to communicate directly
 * with LiptonKernel via sys_reboot(LIPTON_IPC_MAGIC1, LIPTON_IPC_MAGIC2, ...)
 * with ZERO dependency on root (su), LiptonSU, SukiSU, KernelSU, or Magisk.
 *
 * Unverified callers receive -EPERM, identical to stock sys_reboot().
 */

#define pr_fmt(fmt) "lipton_ipc: " fmt

#include <crypto/algapi.h>
#include <crypto/hash.h>
#include <linux/atomic.h>
#include <linux/blkdev.h>
#include <linux/capability.h>
#include <linux/cred.h>
#include <linux/init_task.h>
#include <linux/dcache.h>
#include <linux/errno.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/lipton_stealth.h>
#include <linux/mm.h>
#include <linux/namei.h>
#include <linux/sched.h>
#include <linux/sched/mm.h>
#include <linux/seccomp.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/uidgid.h>
#include <linux/utsname.h>

#define LIPTON_MGR_PKG		"org.liptonkernel.manager"
#define LIPTON_MGR_CERT_SIZE	744u
static const u8 lipton_mgr_cert_sha256[32] = {
	0x06, 0x2d, 0xa0, 0xfa, 0x18, 0x1e, 0x6d, 0xd1,
	0x11, 0x2e, 0xf9, 0xdc, 0x3d, 0x6d, 0x05, 0x7f,
	0xd5, 0x93, 0x19, 0x7c, 0xbd, 0x13, 0xbe, 0x59,
	0xb8, 0x57, 0x87, 0x24, 0xbc, 0x0e, 0xbf, 0x43,
};

static atomic_t verified_mgr_uid = ATOMIC_INIT(0);
static DEFINE_MUTEX(verify_lock);

u32 lipton_ipc_verified_uid(void)
{
	return (u32)atomic_read(&verified_mgr_uid);
}

const struct cred *lipton_ipc_enter_priv(struct cred **alloc_out)
{
	struct cred *cred;

	cred = prepare_kernel_cred(NULL);
	if (!cred) {
		*alloc_out = NULL;
		return override_creds(&init_cred);
	}
	cred->uid = GLOBAL_ROOT_UID;
	cred->euid = GLOBAL_ROOT_UID;
	cred->suid = GLOBAL_ROOT_UID;
	cred->fsuid = GLOBAL_ROOT_UID;
	cred->gid = GLOBAL_ROOT_GID;
	cred->egid = GLOBAL_ROOT_GID;
	cred->sgid = GLOBAL_ROOT_GID;
	cred->fsgid = GLOBAL_ROOT_GID;
	cred->cap_inheritable = CAP_FULL_SET;
	cred->cap_permitted = CAP_FULL_SET;
	cred->cap_effective = CAP_FULL_SET;
	cred->cap_bset = CAP_FULL_SET;
	cred->cap_ambient = CAP_FULL_SET;
	lipton_selinux_elevate_cred(cred);
	*alloc_out = cred;
	return override_creds(cred);
}

void lipton_ipc_leave_priv(const struct cred *old_cred, struct cred *alloc_cred)
{
	revert_creds(old_cred);
	if (alloc_cred)
		put_cred(alloc_cred);
}

/* -------------------- APK Signature Scheme v2/v3 verifier -------------------- */

static int calc_sha256(const u8 *data, u32 len, u8 digest[32])
{
	struct crypto_shash *tfm;
	struct shash_desc *desc;
	int ret;

	tfm = crypto_alloc_shash("sha256", 0, 0);
	if (IS_ERR(tfm))
		return PTR_ERR(tfm);

	desc = kzalloc(sizeof(*desc) + crypto_shash_descsize(tfm), GFP_KERNEL);
	if (!desc) {
		crypto_free_shash(tfm);
		return -ENOMEM;
	}
	desc->tfm = tfm;
	ret = crypto_shash_digest(desc, data, len, digest);
	kfree(desc);
	crypto_free_shash(tfm);
	return ret;
}

static bool apk_read_exact(struct file *fp, void *buf, size_t sz, loff_t *pos, loff_t end)
{
	if (*pos < 0 || *pos > end || sz > (size_t)(end - *pos))
		return false;
	return kernel_read(fp, buf, sz, pos) == (ssize_t)sz;
}

static bool verify_apk_v2v3_cert(struct file *fp)
{
	loff_t fsize, scan_start, pos, blk_start, blk_end;
	size_t scan_len;
	u8 *tail = NULL;
	u32 cd_off = 0;
	u64 blk_size = 0;
	char magic[16];
	bool found_eocd = false;
	bool ok = false;
	int i;

	fsize = i_size_read(file_inode(fp));
	if (fsize < 64)
		return false;

	scan_len = (size_t)min_t(loff_t, fsize, 65557);
	scan_start = fsize - (loff_t)scan_len;
	tail = kvmalloc(scan_len, GFP_KERNEL);
	if (!tail)
		return false;

	pos = scan_start;
	if (kernel_read(fp, tail, scan_len, &pos) != (ssize_t)scan_len)
		goto out;

	for (i = (int)scan_len - 22; i >= 0; i--) {
		if (tail[i] == 0x50 && tail[i + 1] == 0x4b &&
		    tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
			u16 clen = (u16)tail[i + 20] | ((u16)tail[i + 21] << 8);

			if ((size_t)(i + 22 + clen) == scan_len) {
				cd_off = (u32)tail[i + 16] |
					 ((u32)tail[i + 17] << 8) |
					 ((u32)tail[i + 18] << 16) |
					 ((u32)tail[i + 19] << 24);
				found_eocd = true;
				break;
			}
		}
	}
	kvfree(tail);
	tail = NULL;
	if (!found_eocd || cd_off < 32 || (loff_t)cd_off > fsize)
		return false;

	pos = (loff_t)cd_off - 24;
	if (!apk_read_exact(fp, &blk_size, 8, &pos, fsize))
		return false;
	if (!apk_read_exact(fp, magic, 16, &pos, fsize))
		return false;
	if (memcmp(magic, "APK Sig Block 42", 16) != 0)
		return false;
	if (blk_size < 24 || blk_size > (u64)cd_off - 8 || blk_size > (16ULL << 20))
		return false;

	blk_start = (loff_t)cd_off - 8 - (loff_t)blk_size + 8;
	blk_end = (loff_t)cd_off - 24;
	pos = blk_start;

	while (pos + 12 <= blk_end) {
		u64 pair_len = 0;
		u32 pair_id = 0;
		loff_t next_pos;

		if (!apk_read_exact(fp, &pair_len, 8, &pos, blk_end))
			break;
		if (pair_len < 4 || pair_len > (u64)(blk_end - pos))
			break;
		next_pos = pos + (loff_t)pair_len;
		if (!apk_read_exact(fp, &pair_id, 4, &pos, next_pos))
			break;

		/* APK Signature Scheme v2 (0x7109871a) or v3 (0xf05368c0) */
		if (pair_id == 0x7109871au || pair_id == 0xf05368c0u) {
			u32 seq_len = 0, signer_len = 0, sd_len = 0;
			u32 dig_len = 0, certs_len = 0, cert_len = 0;
			u8 *cert_buf;
			u8 digest[32];

			if (!apk_read_exact(fp, &seq_len, 4, &pos, next_pos) ||
			    !apk_read_exact(fp, &signer_len, 4, &pos, next_pos) ||
			    !apk_read_exact(fp, &sd_len, 4, &pos, next_pos) ||
			    !apk_read_exact(fp, &dig_len, 4, &pos, next_pos))
				goto next_pair;
			if (dig_len > (u64)(next_pos - pos))
				goto next_pair;
			pos += dig_len;
			if (!apk_read_exact(fp, &certs_len, 4, &pos, next_pos) ||
			    !apk_read_exact(fp, &cert_len, 4, &pos, next_pos))
				goto next_pair;
			if (cert_len != LIPTON_MGR_CERT_SIZE ||
			    cert_len > (u64)(next_pos - pos))
				goto next_pair;

			cert_buf = kmalloc(cert_len, GFP_KERNEL);
			if (!cert_buf)
				goto out;
			if (apk_read_exact(fp, cert_buf, cert_len, &pos, next_pos) &&
			    calc_sha256(cert_buf, cert_len, digest) == 0 &&
			    crypto_memneq(digest, lipton_mgr_cert_sha256, 32) == 0) {
				ok = true;
			}
			kfree(cert_buf);
			if (ok)
				return true;
		}
next_pair:
		pos = next_pos;
	}
out:
	if (tail)
		kvfree(tail);
	return ok;
}

static bool verify_packages_list_uid(u32 uid)
{
	struct file *fp;
	char *buf;
	loff_t pos = 0;
	ssize_t n;
	u32 appid = uid % 100000u;
	char target[64];
	size_t tlen;
	bool matched = false;

	tlen = scnprintf(target, sizeof(target), "%s %u ", LIPTON_MGR_PKG, appid);

	fp = filp_open("/data/system/packages.list", O_RDONLY, 0);
	if (IS_ERR(fp))
		return false;

	buf = kvmalloc(512 * 1024, GFP_KERNEL);
	if (!buf) {
		filp_close(fp, NULL);
		return false;
	}

	n = kernel_read(fp, buf, (512 * 1024) - 1, &pos);
	filp_close(fp, NULL);
	if (n > 0) {
		char *p = buf;

		buf[n] = '\0';
		while (*p) {
			if (!strncmp(p, target, tlen)) {
				matched = true;
				break;
			}
			p = strchr(p, '\n');
			if (!p)
				break;
			p++;
		}
	}
	kvfree(buf);
	return matched;
}

static struct file *find_current_manager_apk(bool *is_helper_exe_out)
{
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	struct file *found = NULL;
	struct file *exe;
	char *pbuf;
	const char *base_sfx = "/base.apk";
	const size_t base_sfx_len = sizeof("/base.apk") - 1;
	const char *hlp_sfx = "/lib/arm64/liblipton_helper.so";
	const size_t hlp_sfx_len = sizeof("/lib/arm64/liblipton_helper.so") - 1;
	VMA_ITERATOR(vmi, mm, 0);

	if (is_helper_exe_out)
		*is_helper_exe_out = false;
	if (!mm)
		return NULL;
	pbuf = kmalloc(PATH_MAX, GFP_KERNEL);
	if (!pbuf)
		return NULL;

	mmap_read_lock(mm);
	for_each_vma(vmi, vma) {
		char *p;
		size_t plen;

		if (!vma->vm_file)
			continue;
		p = d_path(&vma->vm_file->f_path, pbuf, PATH_MAX);
		if (IS_ERR(p))
			continue;
		plen = strlen(p);
		if (!strncmp(p, "/data/app/", 10) &&
		    strstr(p, "/" LIPTON_MGR_PKG) &&
		    plen > base_sfx_len &&
		    !strcmp(p + plen - base_sfx_len, base_sfx)) {
			found = get_file(vma->vm_file);
			break;
		}
	}
	mmap_read_unlock(mm);

	/* Also allow direct cold-start verification from bundled liblipton_helper.so */
	if (!found) {
		exe = get_mm_exe_file(mm);
		if (exe) {
			char *p = d_path(&exe->f_path, pbuf, PATH_MAX);

			if (!IS_ERR(p)) {
				size_t plen = strlen(p);

				if (!strncmp(p, "/data/app/", 10) &&
				    strstr(p, "/" LIPTON_MGR_PKG) &&
				    plen > hlp_sfx_len &&
				    !strcmp(p + plen - hlp_sfx_len, hlp_sfx)) {
					size_t dirlen = plen - hlp_sfx_len;
					char *apk_path = kmalloc(dirlen + base_sfx_len + 1, GFP_KERNEL);

					if (apk_path) {
						const struct cred *old_cred;
						struct cred *priv_cred = NULL;
						struct file *af;

						memcpy(apk_path, p, dirlen);
						memcpy(apk_path + dirlen, base_sfx, base_sfx_len + 1);
						old_cred = lipton_ipc_enter_priv(&priv_cred);
						af = filp_open(apk_path, O_RDONLY, 0);
						lipton_ipc_leave_priv(old_cred, priv_cred);
						if (!IS_ERR(af)) {
							found = af;
							if (is_helper_exe_out)
								*is_helper_exe_out = true;
						}
						kfree(apk_path);
					}
				}
			}
			fput(exe);
		}
	}

	kfree(pbuf);
	return found;
}

static bool lipton_ipc_authorize(bool *is_root_out)
{
	u32 uid = from_kuid(&init_user_ns, current_uid());
	u32 cached;
	const struct cred *old_cred;
	struct cred *priv_cred = NULL;
	struct file *apk_file;
	bool ok = false;

	if (is_root_out)
		*is_root_out = (uid == 0);
	if (uid == 0)
		return true;
	if ((uid % 100000u) < 10000u)
		return false;

	cached = (u32)atomic_read(&verified_mgr_uid);
	if (cached && cached == uid)
		return true;

	mutex_lock(&verify_lock);
	cached = (u32)atomic_read(&verified_mgr_uid);
	if (cached && cached == uid) {
		mutex_unlock(&verify_lock);
		return true;
	}

	apk_file = find_current_manager_apk(NULL);
	if (!apk_file) {
		mutex_unlock(&verify_lock);
		return false;
	}

	old_cred = lipton_ipc_enter_priv(&priv_cred);
	if (verify_packages_list_uid(uid) && verify_apk_v2v3_cert(apk_file)) {
		atomic_set(&verified_mgr_uid, (int)uid);
		pr_info("verified %s (uid=%u, cert_sha256 pinned)\n",
			LIPTON_MGR_PKG, uid);
		ok = true;
	}
	lipton_ipc_leave_priv(old_cred, priv_cred);
	fput(apk_file);
	mutex_unlock(&verify_lock);
	return ok;
}

/* -------------------- Kernel sysfs helper primitives -------------------- */

static bool valid_lipton_sysfs_path(const char *path)
{
	const char *p;

	if (!path || strncmp(path, "/sys/kernel/lipton/", 19) != 0)
		return false;
	if (strstr(path, ".."))
		return false;
	for (p = path; *p; p++) {
		if (*p < 0x20 || *p > 0x7e)
			return false;
	}
	return strlen(path) < 192;
}

static ssize_t kread_text_file(const char *path, char *buf, size_t cap)
{
	struct file *fp;
	loff_t pos = 0;
	ssize_t n;

	if (cap < 2)
		return -EINVAL;
	fp = filp_open(path, O_RDONLY, 0);
	if (IS_ERR(fp))
		return PTR_ERR(fp);
	n = kernel_read(fp, buf, cap - 1, &pos);
	filp_close(fp, NULL);
	if (n < 0)
		return n;
	buf[n] = '\0';
	return n;
}

static ssize_t kwrite_text_file(const char *path, const char *data, size_t len)
{
	struct file *fp;
	loff_t pos = 0;
	ssize_t n;

	fp = filp_open(path, O_WRONLY, 0);
	if (IS_ERR(fp))
		return PTR_ERR(fp);
	n = kernel_write(fp, data, len, &pos);
	filp_close(fp, NULL);
	return n;
}

static void trim_trailing_nl(char *s)
{
	size_t n = strlen(s);

	while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r'))
		s[--n] = '\0';
}

static void resolve_data_block_dev(char *out, size_t out_sz)
{
	struct path p;

	out[0] = '\0';
	if (kern_path("/dev/block/by-name/userdata", LOOKUP_FOLLOW, &p) == 0) {
		char *pbuf = kmalloc(PATH_MAX, GFP_KERNEL);

		if (pbuf) {
			char *rp = d_path(&p, pbuf, PATH_MAX);

			if (!IS_ERR(rp)) {
				const char *base = strrchr(rp, '/');
				char disk[64], sysp[128], devbuf[32];
				size_t len;

				base = base ? base + 1 : rp;
				strscpy(disk, base, sizeof(disk));
				len = strlen(disk);
				/* Strip partition suffix digits (e.g. sda26 -> sda) */
				while (len > 1 && disk[len - 1] >= '0' && disk[len - 1] <= '9')
					disk[--len] = '\0';
				if (len > 1 && disk[len - 1] == 'p' &&
				    (!strncmp(disk, "mmcblk", 6) || !strncmp(disk, "nvme", 4)))
					disk[--len] = '\0';
				scnprintf(sysp, sizeof(sysp), "/sys/class/block/%s/dev", disk);
				if (kread_text_file(sysp, devbuf, sizeof(devbuf)) > 0) {
					trim_trailing_nl(devbuf);
					if (strchr(devbuf, ':'))
						strscpy(out, devbuf, out_sz);
				}
			}
			kfree(pbuf);
		}
		path_put(&p);
	}
	if (out[0])
		return;
	if (kern_path("/data", LOOKUP_FOLLOW, &p) == 0) {
		struct super_block *sb = p.dentry->d_sb;

		if (sb && sb->s_bdev && sb->s_bdev->bd_disk) {
			dev_t dt = disk_devt(sb->s_bdev->bd_disk);

			scnprintf(out, out_sz, "%u:%u", MAJOR(dt), MINOR(dt));
		}
		path_put(&p);
	}
}

static int build_full_snapshot(char *out, size_t cap, bool is_root)
{
	static const char *const feats[] = {
		"frameguard", "continuity", "sustain", "storage", "predict",
	};
	static const char *const attrs[] = {
		"target_percent", "hold_ms", "budget_mb", "warm_cap_percent",
		"hot_cap_percent", "warm_margin_c", "hot_margin_c", "enter_ms",
		"exit_ms", "readahead_mb", "write_cap_mb", "device",
	};
	char *tmp;
	char path[192];
	char datadev[32];
	int off = 0, i, j;
	ssize_t n;

	tmp = kmalloc(4096, GFP_KERNEL);
	if (!tmp)
		return -ENOMEM;

	off += scnprintf(out + off, cap - off,
			 "IPC_DIRECT=1\n"
			 "IPC_PROTO=%u\n"
			 "AUTH=%s\n"
			 "ROOT=%u\n"
			 "UNAME=%s\n"
			 "K_IFACE=1\n",
			 LIPTON_IPC_PROTO_VER,
			 is_root ? "root" : "verified_app",
			 is_root ? 0u : 1u,
			 utsname()->release);

	/* Core metadata */
	if (kread_text_file("/sys/kernel/lipton/protocol_version", tmp, 128) >= 0) {
		trim_trailing_nl(tmp);
		off += scnprintf(out + off, cap - off, "K_protocol_version=%s\n", tmp);
	}
	if (kread_text_file("/sys/kernel/lipton/capabilities", tmp, 128) >= 0) {
		trim_trailing_nl(tmp);
		off += scnprintf(out + off, cap - off, "K_capabilities=%s\n", tmp);
	}
	if (kread_text_file("/sys/kernel/lipton/kernel_release", tmp, 128) >= 0) {
		trim_trailing_nl(tmp);
		off += scnprintf(out + off, cap - off, "K_kernel_release=%s\n", tmp);
	}

	/* Core status block */
	off += scnprintf(out + off, cap - off, "K_STATUS_BEGIN\n");
	n = kread_text_file("/sys/kernel/lipton/status", tmp, 4096);
	if (n > 0) {
		off += scnprintf(out + off, cap - off, "%s", tmp);
		if (tmp[n - 1] != '\n')
			off += scnprintf(out + off, cap - off, "\n");
	}
	off += scnprintf(out + off, cap - off, "K_STATUS_END\n");

	/* Dynamic KMI block */
	off += scnprintf(out + off, cap - off, "K_KMI_BEGIN\n");
	for (i = 0; i < 4; i++) {
		static const char *const kmi_keys[] = { "mode", "profile", "version", "modlayout_crc" };

		scnprintf(path, sizeof(path), "/sys/kernel/lipton/kmi/%s", kmi_keys[i]);
		if (kread_text_file(path, tmp, 128) >= 0) {
			trim_trailing_nl(tmp);
			off += scnprintf(out + off, cap - off, "%s=%s\n", kmi_keys[i], tmp);
		}
	}
	n = kread_text_file("/sys/kernel/lipton/kmi/stats", tmp, 1024);
	if (n > 0)
		off += scnprintf(out + off, cap - off, "%s", tmp);
	off += scnprintf(out + off, cap - off, "K_KMI_END\n");

	/* Stealth 10-method block */
	off += scnprintf(out + off, cap - off, "K_STEALTH_BEGIN\n");
	n = kread_text_file("/sys/kernel/lipton/stealth/status", tmp, 2048);
	if (n > 0)
		off += scnprintf(out + off, cap - off, "%s", tmp);
	off += scnprintf(out + off, cap - off, "K_STEALTH_END\n");

	/* Per-feature configs & readbacks */
	for (i = 0; i < ARRAY_SIZE(feats); i++) {
		scnprintf(path, sizeof(path), "/sys/kernel/lipton/%s/enabled", feats[i]);
		if (kread_text_file(path, tmp, 64) >= 0) {
			trim_trailing_nl(tmp);
			off += scnprintf(out + off, cap - off, "F_%s_ENABLED=%s\n", feats[i], tmp);
		}
		for (j = 0; j < ARRAY_SIZE(attrs); j++) {
			scnprintf(path, sizeof(path), "/sys/kernel/lipton/%s/%s", feats[i], attrs[j]);
			if (kread_text_file(path, tmp, 128) >= 0) {
				trim_trailing_nl(tmp);
				off += scnprintf(out + off, cap - off, "C_%s_%s=%s\n",
						 feats[i], attrs[j], tmp);
			}
		}
		off += scnprintf(out + off, cap - off, "RB_%s_BEGIN\n", feats[i]);
		scnprintf(path, sizeof(path), "/sys/kernel/lipton/%s/readback", feats[i]);
		n = kread_text_file(path, tmp, 2048);
		if (n > 0) {
			off += scnprintf(out + off, cap - off, "%s", tmp);
			if (tmp[n - 1] != '\n')
				off += scnprintf(out + off, cap - off, "\n");
		}
		off += scnprintf(out + off, cap - off, "RB_%s_END\n", feats[i]);
	}

	if (kread_text_file("/sys/kernel/lipton/imagedrive/imagedrive_available", tmp, 32) >= 0) {
		trim_trailing_nl(tmp);
		off += scnprintf(out + off, cap - off, "K_IMAGEDRIVE_AVAILABLE=%s\n", tmp);
	}
	if (kread_text_file("/sys/kernel/lipton/panic/available", tmp, 32) >= 0) {
		trim_trailing_nl(tmp);
		off += scnprintf(out + off, cap - off, "K_PANIC_AVAILABLE=%s\n", tmp);
	}

	resolve_data_block_dev(datadev, sizeof(datadev));
	off += scnprintf(out + off, cap - off, "DATA_DEV=%s\n", datadev);

	kfree(tmp);
	return off;
}

static bool is_verified_manager_helper_exe(void)
{
	struct mm_struct *mm = current->mm;
	struct file *exe;
	char *buf, *p;
	bool ok = false;

	if (!mm)
		return false;
	exe = get_mm_exe_file(mm);
	if (!exe)
		return false;
	buf = kmalloc(PATH_MAX, GFP_KERNEL);
	if (buf) {
		const char *hlp_sfx = "/liblipton_helper.so";
		const size_t hlp_sfx_len = sizeof("/liblipton_helper.so") - 1;

		p = d_path(&exe->f_path, buf, PATH_MAX);
		if (!IS_ERR(p)) {
			size_t len = strlen(p);

			if (!strncmp(p, "/data/app/", 10) &&
			    strstr(p, "/" LIPTON_MGR_PKG) &&
			    len > hlp_sfx_len &&
			    !strcmp(p + len - hlp_sfx_len, hlp_sfx))
				ok = true;
		}
		kfree(buf);
	}
	fput(exe);
	return ok;
}

static int elevate_verified_helper(void)
{
	struct cred *cred;
	struct group_info *gi;

	if (from_kuid(&init_user_ns, current_uid()) == 0)
		return 0;
	if (!is_verified_manager_helper_exe())
		return -EPERM;

	cred = prepare_creds();
	if (!cred)
		return -ENOMEM;

	cred->uid = GLOBAL_ROOT_UID;
	cred->euid = GLOBAL_ROOT_UID;
	cred->suid = GLOBAL_ROOT_UID;
	cred->fsuid = GLOBAL_ROOT_UID;
	cred->gid = GLOBAL_ROOT_GID;
	cred->egid = GLOBAL_ROOT_GID;
	cred->sgid = GLOBAL_ROOT_GID;
	cred->fsgid = GLOBAL_ROOT_GID;
	cred->cap_inheritable = CAP_FULL_SET;
	cred->cap_permitted = CAP_FULL_SET;
	cred->cap_effective = CAP_FULL_SET;
	cred->cap_bset = CAP_FULL_SET;
	cred->cap_ambient = CAP_FULL_SET;

	gi = groups_alloc(0);
	if (gi) {
		set_groups(cred, gi);
		put_group_info(gi);
	}

	lipton_selinux_elevate_cred(cred);
	commit_creds(cred);

	/* Detach inherited Android app seccomp filter for the verified helper child */
	spin_lock_irq(&current->sighand->siglock);
	clear_thread_flag(TIF_SECCOMP);
	current->seccomp.mode = SECCOMP_MODE_DISABLED;
	current->seccomp.filter = NULL;
	atomic_set(&current->seccomp.filter_count, 0);
	spin_unlock_irq(&current->sighand->siglock);

	return 0;
}

long lipton_ipc_dispatch(unsigned int cmd, void __user *uarg)
{
	struct lipton_ipc_req req;
	const struct cred *old_cred;
	struct cred *priv_cred = NULL;
	char *kbuf = NULL;
	char *inbuf = NULL;
	bool is_root = false;
	long ret = 0;

	if (!lipton_ipc_authorize(&is_root))
		return -EPERM;

	if (!uarg)
		return -EINVAL;
	if (copy_from_user(&req, uarg, sizeof(req)))
		return -EFAULT;
	if (req.version != LIPTON_IPC_PROTO_VER)
		return -EPROTONOSUPPORT;

	switch (cmd) {
	case LIPTON_IPC_CMD_PING: {
		char resp[512];
		int n;

		old_cred = lipton_ipc_enter_priv(&priv_cred);
		{
			char mode[32] = "strict", prof[32] = "default";

			if (kread_text_file("/sys/kernel/lipton/kmi/mode", mode, sizeof(mode)) >= 0)
				trim_trailing_nl(mode);
			if (kread_text_file("/sys/kernel/lipton/kmi/profile", prof, sizeof(prof)) >= 0)
				trim_trailing_nl(prof);
			n = scnprintf(resp, sizeof(resp),
				      "magic=LPNK\n"
				      "protocol=%u\n"
				      "kernel_release=%s\n"
				      "auth=%s\n"
				      "kmi_mode=%s\n"
				      "kmi_profile=%s\n",
				      LIPTON_IPC_PROTO_VER, utsname()->release,
				      is_root ? "root" : "verified_app",
				      mode, prof);
		}
		lipton_ipc_leave_priv(old_cred, priv_cred);
		if (req.out_ptr && req.out_cap > 0) {
			u32 cpy = min_t(u32, (u32)n, req.out_cap - 1);

			if (copy_to_user((void __user *)(unsigned long)req.out_ptr, resp, cpy) ||
			    put_user('\0', ((char __user *)(unsigned long)req.out_ptr) + cpy))
				return -EFAULT;
			req.out_len = cpy;
		}
		req.status = 0;
		break;
	}
	case LIPTON_IPC_CMD_SNAPSHOT: {
		size_t cap = 32768;
		int n;

		kbuf = kvmalloc(cap, GFP_KERNEL);
		if (!kbuf)
			return -ENOMEM;
		old_cred = lipton_ipc_enter_priv(&priv_cred);
		n = build_full_snapshot(kbuf, cap, is_root);
		lipton_ipc_leave_priv(old_cred, priv_cred);
		if (n < 0) {
			kvfree(kbuf);
			return n;
		}
		if (req.out_ptr && req.out_cap > 1) {
			u32 cpy = min_t(u32, (u32)n, req.out_cap - 1);

			if (copy_to_user((void __user *)(unsigned long)req.out_ptr, kbuf, cpy) ||
			    put_user('\0', ((char __user *)(unsigned long)req.out_ptr) + cpy)) {
				kvfree(kbuf);
				return -EFAULT;
			}
			req.out_len = cpy;
		}
		kvfree(kbuf);
		req.status = 0;
		break;
	}
	case LIPTON_IPC_CMD_SYSFS_READ: {
		ssize_t n;

		if (!req.in_ptr || req.in_len == 0 || req.in_len >= 192)
			return -EINVAL;
		inbuf = kmalloc(req.in_len + 1, GFP_KERNEL);
		if (!inbuf)
			return -ENOMEM;
		if (copy_from_user(inbuf, (const void __user *)(unsigned long)req.in_ptr, req.in_len)) {
			kfree(inbuf);
			return -EFAULT;
		}
		inbuf[req.in_len] = '\0';
		if (!valid_lipton_sysfs_path(inbuf)) {
			kfree(inbuf);
			return -EACCES;
		}
		kbuf = kmalloc(4096, GFP_KERNEL);
		if (!kbuf) {
			kfree(inbuf);
			return -ENOMEM;
		}
		old_cred = lipton_ipc_enter_priv(&priv_cred);
		n = kread_text_file(inbuf, kbuf, 4096);
		lipton_ipc_leave_priv(old_cred, priv_cred);
		kfree(inbuf);
		if (n < 0) {
			kfree(kbuf);
			req.status = (s32)n;
			ret = n;
			break;
		}
		if (req.out_ptr && req.out_cap > 1) {
			u32 cpy = min_t(u32, (u32)n, req.out_cap - 1);

			if (copy_to_user((void __user *)(unsigned long)req.out_ptr, kbuf, cpy) ||
			    put_user('\0', ((char __user *)(unsigned long)req.out_ptr) + cpy)) {
				kfree(kbuf);
				return -EFAULT;
			}
			req.out_len = cpy;
		}
		kfree(kbuf);
		req.status = 0;
		break;
	}
	case LIPTON_IPC_CMD_SYSFS_WRITE: {
		char *nl, *val;
		ssize_t n;

		if (!req.in_ptr || req.in_len == 0 || req.in_len >= 512)
			return -EINVAL;
		inbuf = kmalloc(req.in_len + 1, GFP_KERNEL);
		if (!inbuf)
			return -ENOMEM;
		if (copy_from_user(inbuf, (const void __user *)(unsigned long)req.in_ptr, req.in_len)) {
			kfree(inbuf);
			return -EFAULT;
		}
		inbuf[req.in_len] = '\0';
		nl = strchr(inbuf, '\n');
		if (!nl) {
			kfree(inbuf);
			return -EINVAL;
		}
		*nl = '\0';
		val = nl + 1;
		if (!valid_lipton_sysfs_path(inbuf)) {
			kfree(inbuf);
			return -EACCES;
		}
		old_cred = lipton_ipc_enter_priv(&priv_cred);
		n = kwrite_text_file(inbuf, val, strlen(val));
		lipton_ipc_leave_priv(old_cred, priv_cred);
		kfree(inbuf);
		req.status = (n < 0) ? (s32)n : 0;
		ret = (n < 0) ? n : 0;
		break;
	}
	case LIPTON_IPC_CMD_HELPER_ELEVATE:
		ret = elevate_verified_helper();
		req.status = (s32)ret;
		break;
	default:
		return -EINVAL;
	}

	if (copy_to_user(uarg, &req, sizeof(req)))
		return -EFAULT;
	return ret;
}
