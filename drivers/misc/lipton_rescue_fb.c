// SPDX-License-Identifier: GPL-2.0
/*
 * LiptonKernel 6.1.194 Rescue Framebuffer Console & Zero-Module Key Reader (/dev/lipton_fb)
 * + Early AMOLED Panic Dumper (kmsg_dumper for KMSG_DUMP_PANIC).
 *
 * - Maps ABL's splash framebuffer (splash_region @ 0xe3940000, System RAM) via
 *   memremap(MEMREMAP_WB) + dcache_clean_poc() ONLY while opened.
 * - Reads PMK8550 PON_HLOS (PPID 0x0013, reg 0x10 PON_RT_STS) via read-only
 *   SPMI PMIC Arbiter v7 observer channel ONLY while opened, then iounmaps on
 *   close() -> Stage 1 needs ZERO .ko modules before Android first_stage_init!
 * - Zero KMI/ABI struct or symbol changes.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/font.h>
#include <linux/kmsg_dump.h>
#include <linux/delay.h>
#include <asm/cacheflush.h>

#define LFB_W        1220
#define LFB_H        2712
#define LFB_STRIDE   (LFB_W * 4)
#define LFB_SCALE    2
#define LFB_GW       (8 * LFB_SCALE)
#define LFB_GH       (16 * LFB_SCALE)
#define LFB_PAD_X    28
#define LFB_PAD_Y    80
#define LFB_COLS     ((LFB_W - 2 * LFB_PAD_X) / LFB_GW)
#define LFB_ROWS     ((LFB_H - 2 * LFB_PAD_Y) / LFB_GH)

#define COL_BG       0xFF0B1020U
#define COL_PANIC_BG 0xFF1F0606U
#define COL_BANNER   0xFF101828U
#define COL_FG       0xFFE8F0FFU
#define COL_CYAN     0xFF38BDF8U
#define COL_YELLOW   0xFFFACC15U
#define COL_GREEN    0xFF4ADE80U
#define COL_RED      0xFFF87171U
#define COL_DIM      0xFF94A3B8U

/* SPMI PMIC Arbiter v7 observer constants (Peridot SM8635 PMK8550 PON_HLOS) */
#define SPMI_ARB_CMD_OFF      0x00
#define SPMI_ARB_STATUS_OFF   0x08
#define SPMI_ARB_RDATA0_OFF   0x18
#define SPMI_ARB_STATUS_DONE  BIT(0)
#define SPMI_ARB_STATUS_ERR   (BIT(1) | BIT(2) | BIT(3))
#define SPMI_OP_EXT_READL     1U
#define PON_PPID_PMK8550      0x0013U /* sid=0, periph=0x13 (pon_hlos@1300) */
#define PON_REG_SUBTYPE       0x05U
#define PON_REG_RT_STS        0x10U

static DEFINE_MUTEX(lfb_lock);
static phys_addr_t lfb_phys;
static size_t lfb_size;
static void *lfb_base;
static bool lfb_is_wb;
static int lfb_open_cnt;
static const struct font_desc *lfb_font;

/* SPMI v7 observer state (only mapped while /dev/lipton_fb is open!) */
static phys_addr_t spmi_core_phys = 0x0c400000ULL;
static size_t spmi_core_size = 0x3000UL;
static phys_addr_t spmi_obs_phys = 0x0c440000ULL;
static size_t spmi_obs_size = 0x80000UL;
static u32 spmi_ee;
static void __iomem *spmi_obs_base;
static int spmi_pon_apid = -1;
static u8 spmi_pon_subtype = 0x09; /* GEN3 HLOS default */

static int cur_col, cur_row;
static u32 cur_fg = COL_FG;
static u32 cur_bg = COL_BG;
static int esc_state;
static int esc_num;
static int dirty_y0, dirty_y1;

static int spmi_obs_read_u8(u8 reg_off, u8 *out)
{
	u32 obs_off, cmd, st;
	int timeout = 1000;

	if (!spmi_obs_base || spmi_pon_apid < 0)
		return -ENODEV;

	obs_off = 0x8000U * spmi_ee + 0x20U * (u32)spmi_pon_apid;
	if (obs_off + 0x20U > spmi_obs_size)
		return -EINVAL;

	cmd = (SPMI_OP_EXT_READL << 27) | ((u32)reg_off << 4);
	writel_relaxed(cmd, spmi_obs_base + obs_off + SPMI_ARB_CMD_OFF);

	while (timeout--) {
		st = readl_relaxed(spmi_obs_base + obs_off + SPMI_ARB_STATUS_OFF);
		if (st & SPMI_ARB_STATUS_DONE) {
			if (st & SPMI_ARB_STATUS_ERR)
				return -EIO;
			*out = (u8)(readl_relaxed(spmi_obs_base + obs_off + SPMI_ARB_RDATA0_OFF) & 0xffU);
			return 0;
		}
		udelay(1);
	}
	return -ETIMEDOUT;
}

static void spmi_keys_open(void)
{
	void __iomem *core;
	u32 apid, max_apid, val;
	u8 sub = 0;

	spmi_pon_apid = -1;
	spmi_obs_base = NULL;

	core = ioremap(spmi_core_phys, spmi_core_size);
	if (!core)
		return;

	max_apid = (spmi_core_size > 0x2000UL) ? (u32)((spmi_core_size - 0x2000UL) / 4UL) : 0;
	if (max_apid > 1024U)
		max_apid = 1024U;

	for (apid = 0; apid < max_apid; apid++) {
		val = readl_relaxed(core + 0x2000U + 4U * apid);
		if (!val)
			continue;
		if (((val >> 8) & 0xfffU) == PON_PPID_PMK8550) {
			spmi_pon_apid = (int)apid;
			break;
		}
	}
	iounmap(core);

	if (spmi_pon_apid < 0) {
		pr_warn("lipton_rescue_fb: PON_HLOS PPID 0x0013 not found in SPMI core\n");
		return;
	}

	spmi_obs_base = ioremap(spmi_obs_phys, spmi_obs_size);
	if (!spmi_obs_base) {
		spmi_pon_apid = -1;
		return;
	}

	if (spmi_obs_read_u8(PON_REG_SUBTYPE, &sub) == 0 && sub != 0)
		spmi_pon_subtype = sub;

	pr_info("lipton_rescue_fb: SPMI v7 keys ready (apid=%d subtype=0x%02x)\n",
		spmi_pon_apid, spmi_pon_subtype);
}

static void spmi_keys_close(void)
{
	if (spmi_obs_base) {
		iounmap(spmi_obs_base);
		spmi_obs_base = NULL;
	}
	spmi_pon_apid = -1;
}

static inline void lfb_mark_dirty(int y0, int y1)
{
	if (y0 < 0) y0 = 0;
	if (y1 > LFB_H) y1 = LFB_H;
	if (y0 >= y1) return;
	if (y0 < dirty_y0) dirty_y0 = y0;
	if (y1 > dirty_y1) dirty_y1 = y1;
}

static void lfb_flush_dirty(void)
{
	if (!lfb_base || dirty_y0 >= dirty_y1)
		return;
	if (lfb_is_wb) {
		unsigned long start = (unsigned long)lfb_base + (unsigned long)dirty_y0 * LFB_STRIDE;
		unsigned long end   = (unsigned long)lfb_base + (unsigned long)dirty_y1 * LFB_STRIDE;
		dcache_clean_poc(start, end);
	}
	dsb(sy);
	dirty_y0 = LFB_H;
	dirty_y1 = 0;
}

static inline void lfb_fill_rect(int x, int y, int w, int h, u32 color)
{
	int row, col;
	u32 *p;

	if (!lfb_base)
		return;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > LFB_W) w = LFB_W - x;
	if (y + h > LFB_H) h = LFB_H - y;
	if (w <= 0 || h <= 0)
		return;

	for (row = y; row < y + h; row++) {
		p = (u32 *)((u8 *)lfb_base + (size_t)row * LFB_STRIDE + (size_t)x * 4);
		for (col = 0; col < w; col++)
			p[col] = color;
	}
	lfb_mark_dirty(y, y + h);
}

static void lfb_clear_full(u32 bg)
{
	lfb_fill_rect(0, 0, LFB_W, LFB_H, bg);
	cur_col = 0;
	cur_row = 0;
	cur_bg = bg;
}

static void lfb_clear_row(int row, u32 bg)
{
	int py = LFB_PAD_Y + row * LFB_GH;
	lfb_fill_rect(0, py, LFB_W, LFB_GH, bg);
}

static void lfb_draw_glyph(int col, int row, unsigned char ch)
{
	const u8 *glyph;
	int px, py, gy, gx, sy, sx;
	u32 *dst;

	if (!lfb_base || !lfb_font)
		return;
	if (col < 0 || col >= LFB_COLS || row < 0 || row >= LFB_ROWS)
		return;

	glyph = (const u8 *)lfb_font->data + (ch * 16);
	px = LFB_PAD_X + col * LFB_GW;
	py = LFB_PAD_Y + row * LFB_GH;

	for (gy = 0; gy < 16; gy++) {
		u8 bits = glyph[gy];
		for (sy = 0; sy < LFB_SCALE; sy++) {
			dst = (u32 *)((u8 *)lfb_base +
				(size_t)(py + gy * LFB_SCALE + sy) * LFB_STRIDE + (size_t)px * 4);
			for (gx = 0; gx < 8; gx++) {
				u32 c = (bits & (0x80 >> gx)) ? cur_fg : cur_bg;
				for (sx = 0; sx < LFB_SCALE; sx++)
					dst[gx * LFB_SCALE + sx] = c;
			}
		}
	}
	lfb_mark_dirty(py, py + LFB_GH);
}

static void lfb_newline(void)
{
	cur_col = 0;
	cur_row++;
	if (cur_row >= LFB_ROWS) {
		cur_row = LFB_ROWS - 1;
		lfb_clear_row(cur_row, cur_bg);
	}
}

static void lfb_putc(unsigned char ch)
{
	if (esc_state == 0) {
		if (ch == 0x1b) {
			esc_state = 1;
			return;
		}
		if (ch == '\r') {
			cur_col = 0;
			return;
		}
		if (ch == '\n') {
			lfb_newline();
			return;
		}
		if (ch == '\t') {
			int next = (cur_col + 4) & ~3;
			while (cur_col < next && cur_col < LFB_COLS)
				lfb_draw_glyph(cur_col++, cur_row, ' ');
			return;
		}
		if (ch < 32 || ch > 126)
			ch = ' ';
		if (cur_col >= LFB_COLS)
			lfb_newline();
		lfb_draw_glyph(cur_col++, cur_row, ch);
		return;
	}

	if (esc_state == 1) {
		if (ch == '[') {
			esc_state = 2;
			esc_num = 0;
		} else {
			esc_state = 0;
		}
		return;
	}

	if (ch >= '0' && ch <= '9') {
		esc_num = esc_num * 10 + (ch - '0');
		return;
	}

	switch (ch) {
	case 'J':
		if (esc_num == 2)
			lfb_clear_full(COL_BG);
		break;
	case 'H':
		cur_col = 0;
		cur_row = 0;
		break;
	case 'B':
		cur_bg = COL_BANNER;
		cur_fg = COL_FG;
		lfb_fill_rect(0, LFB_PAD_Y + 69 * LFB_GH - 12, LFB_W, 8 * LFB_GH + 24, COL_BANNER);
		lfb_fill_rect(0, LFB_PAD_Y + 69 * LFB_GH - 12, LFB_W, 4, COL_CYAN);
		cur_col = 0;
		cur_row = 69;
		break;
	case 'Z':
		lfb_fill_rect(0, LFB_PAD_Y + 69 * LFB_GH - 16, LFB_W, 9 * LFB_GH + 32, 0xFF000000U);
		cur_col = 0;
		cur_row = 0;
		cur_bg = COL_BG;
		break;
	case 'K':
		while (cur_col < LFB_COLS)
			lfb_draw_glyph(cur_col++, cur_row, ' ');
		break;
	case 'm':
		switch (esc_num) {
		case 0:  cur_fg = COL_FG;     break;
		case 31: cur_fg = COL_RED;    break;
		case 32: cur_fg = COL_GREEN;  break;
		case 33: cur_fg = COL_YELLOW; break;
		case 36: cur_fg = COL_CYAN;   break;
		case 90: cur_fg = COL_DIM;    break;
		default: cur_fg = COL_FG;     break;
		}
		break;
	default:
		break;
	}
	esc_state = 0;
}

static void lfb_puts_raw(const char *s)
{
	while (*s)
		lfb_putc((unsigned char)*s++);
}

static void lfb_panic_dump(struct kmsg_dumper *dumper, enum kmsg_dump_reason reason)
{
	static char kbuf[16384];
	struct kmsg_dump_iter iter;
	size_t len = 0, i, cut_len;

	if (reason != KMSG_DUMP_PANIC)
		return;

	/* Never race an unmap or assume ownership after DRM handoff. */
	if (!mutex_trylock(&lfb_lock))
		return;
	if (!lfb_base || !lfb_font) {
		mutex_unlock(&lfb_lock);
		return;
	}

	esc_state = 0;
	dirty_y0 = LFB_H;
	dirty_y1 = 0;
	lfb_clear_full(COL_PANIC_BG);
	cur_fg = COL_RED;
	lfb_puts_raw("====================================================================\n");
	lfb_puts_raw("  LiptonKernel Gyokuro v1.1 6.1.196 | PANIC\n");
	lfb_puts_raw("====================================================================\n\n");
	cur_fg = COL_FG;

	kmsg_dump_rewind(&iter);
	if (kmsg_dump_get_buffer(&iter, false, kbuf, sizeof(kbuf) - 1, &len) && len > 0) {
		size_t start = 0;
		int lines = 0;

		kbuf[len] = '\0';
		cut_len = len;
		{
			char *stop_pos = strstr(kbuf, "VendorHooks: CPU");
			if (!stop_pos)
				stop_pos = strstr(kbuf, "SMP: stopping secondary CPUs");
			if (stop_pos && (size_t)(stop_pos - kbuf) > 256)
				cut_len = (size_t)(stop_pos - kbuf);
		}

		for (i = cut_len; i > 0; i--) {
			if (kbuf[i - 1] == '\n') {
				if (++lines > 62) {
					start = i;
					break;
				}
			}
		}
		for (i = start; i < cut_len; i++)
			lfb_putc((unsigned char)kbuf[i]);
	} else {
		lfb_puts_raw("  (kmsg_dump_get_buffer returned empty)\n");
	}
	lfb_flush_dirty();
	mutex_unlock(&lfb_lock);
}

static struct kmsg_dumper lfb_dumper = {
	.dump       = lfb_panic_dump,
	.max_reason = KMSG_DUMP_PANIC,
};

static void __maybe_unused lfb_boot_log(void)
{
	static char tail[4096];
	struct kmsg_dump_iter iter;
	size_t n = 0, i, start = 0;
	int lines = 0;

	kmsg_dump_rewind(&iter);
	if (!kmsg_dump_get_buffer(&iter, false, tail, sizeof(tail), &n) || !n)
		return;
	for (i = n; i; i--)
		if (tail[i - 1] == '\n' && ++lines > 46) {
			start = i;
			break;
		}
	lfb_clear_full(COL_BG);
	cur_fg = COL_CYAN;
	lfb_puts_raw("Gyokuro v1.1 6.1.196 | early kernel log | before Android init\n\n");
	cur_fg = COL_FG;
	for (i = start; i < n && cur_row < 67; i++) {
		unsigned char c = tail[i];

		if (c == '\n')
			lfb_newline();
		else if (cur_col < LFB_COLS)
			lfb_putc(c >= 32 && c <= 126 ? c : ' ');
	}
	lfb_flush_dirty();
}

static int lfb_open(struct inode *inode, struct file *filp)
{
	int ret = 0;

	if (!lfb_size)
		return -ENODEV;
	mutex_lock(&lfb_lock);
	if (lfb_open_cnt == 0) {
		lfb_font = find_font("VGA8x16");
		if (!lfb_font) {
			ret = -ENODEV;
			goto out;
		}

		lfb_base = memremap(lfb_phys, lfb_size, MEMREMAP_WB);
		if (lfb_base) {
			lfb_is_wb = true;
		} else {
			lfb_base = memremap(lfb_phys, lfb_size, MEMREMAP_WC);
			lfb_is_wb = false;
		}
		if (!lfb_base) {
			pr_err("lipton_rescue_fb: memremap(%pa, 0x%zx) failed\n", &lfb_phys, lfb_size);
			ret = -ENOMEM;
			goto out;
		}
		spmi_keys_open();
		esc_state = 0;
		cur_fg = COL_FG;
		cur_bg = COL_BG;
		dirty_y0 = LFB_H;
		dirty_y1 = 0;
		if (current->pid == 1)
			do { } while (0); /* lfb_boot_log disabled */
	}
	lfb_open_cnt++;
out:
	mutex_unlock(&lfb_lock);
	return ret;
}

static int lfb_release(struct inode *inode, struct file *filp)
{
	mutex_lock(&lfb_lock);
	if (lfb_open_cnt > 0 && --lfb_open_cnt == 0) {
		spmi_keys_close();
		if (lfb_base) {
			lfb_flush_dirty();
			memunmap(lfb_base);
			lfb_base = NULL;
		}
	}
	mutex_unlock(&lfb_lock);
	return 0;
}

/*
 * Zero-module hardware button poll:
 * read() returns 1 byte bitmask:
 *   bit 0 (0x01) = Power key physically held (KPDPWR_N)
 *   bit 1 (0x02) = VolDown key physically held (RESIN_N)
 *   bit 7 (0x80) = SPMI observer read succeeded
 */
static ssize_t lfb_read(struct file *filp, char __user *ubuf,
			size_t count, loff_t *ppos)
{
	u8 rt = 0, mask = 0;

	if (count < 1)
		return 0;

	mutex_lock(&lfb_lock);
	if (spmi_obs_read_u8(PON_REG_RT_STS, &rt) == 0) {
		mask = 0x80U;
		if (spmi_pon_subtype >= 0x08U) {
			if (rt & BIT(7)) mask |= 0x01U; /* GEN3 KPDPWR_N */
			if (rt & BIT(6)) mask |= 0x02U; /* GEN3 RESIN_N  */
		} else {
			if (rt & BIT(0)) mask |= 0x01U;
			if (rt & BIT(1)) mask |= 0x02U;
		}
	}
	mutex_unlock(&lfb_lock);

	if (copy_to_user(ubuf, &mask, 1))
		return -EFAULT;
	return 1;
}

static ssize_t lfb_write(struct file *filp, const char __user *ubuf,
			 size_t count, loff_t *ppos)
{
	char kbuf[256];
	size_t done = 0;

	mutex_lock(&lfb_lock);
	while (done < count) {
		size_t n = min(count - done, sizeof(kbuf));
		size_t i;

		if (copy_from_user(kbuf, ubuf + done, n)) {
			lfb_flush_dirty();
			mutex_unlock(&lfb_lock);
			return -EFAULT;
		}
		for (i = 0; i < n; i++)
			lfb_putc((unsigned char)kbuf[i]);
		done += n;
	}
	lfb_flush_dirty();
	mutex_unlock(&lfb_lock);
	return (ssize_t)done;
}

static const struct file_operations lfb_fops = {
	.owner   = THIS_MODULE,
	.open    = lfb_open,
	.release = lfb_release,
	.read    = lfb_read,
	.write   = lfb_write,
	.llseek  = noop_llseek,
};

static struct miscdevice lfb_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name  = "lipton_fb",
	.fops  = &lfb_fops,
};

static int __init lipton_rescue_fb_init(void)
{
	struct device_node *rmem, *np;
	struct resource res;
	int idx;

	rmem = of_find_node_by_path("/reserved-memory");
	if (rmem) {
		np = of_get_child_by_name(rmem, "splash_region");
		if (!np)
			np = of_get_child_by_name(rmem, "cont_splash_region");
		if (np) {
			if (of_device_is_available(np) &&
			    of_address_to_resource(np, 0, &res) == 0 &&
			    res.start == 0xe3940000ULL &&
			    !of_property_read_bool(np, "reusable") &&
			    !of_property_read_bool(np, "no-map") &&
			    resource_size(&res) >= (LFB_W * LFB_H * 4)) {
				lfb_phys = res.start;
				lfb_size = LFB_STRIDE * LFB_H;
			}
			of_node_put(np);
		}
		of_node_put(rmem);
	}

	/* Locate primary SPMI PMIC Arbiter (qcom,bus-id == 0) core & obsrvr from DT */
	for_each_compatible_node(np, NULL, "qcom,spmi-pmic-arb") {
		u32 bus_id = 0, ee = 0;

		of_property_read_u32(np, "qcom,bus-id", &bus_id);
		if (bus_id != 0)
			continue;
		of_property_read_u32(np, "qcom,ee", &ee);
		spmi_ee = ee;

		idx = of_property_match_string(np, "reg-names", "core");
		if (idx >= 0 && of_address_to_resource(np, idx, &res) == 0) {
			spmi_core_phys = res.start;
			spmi_core_size = resource_size(&res);
		}
		idx = of_property_match_string(np, "reg-names", "obsrvr");
		if (idx >= 0 && of_address_to_resource(np, idx, &res) == 0) {
			spmi_obs_phys = res.start;
			spmi_obs_size = resource_size(&res);
		}
		of_node_put(np);
		break;
	}

	if (!lfb_size)
		pr_warn("Gyokuro: no validated peridot splash; console disabled\n");
	kmsg_dump_register(&lfb_dumper);
	pr_info("lipton_rescue_fb: splash @ %pa, spmi core=%pa obs=%pa ee=%u\n",
		&lfb_phys, &spmi_core_phys, &spmi_obs_phys, spmi_ee);
	return misc_register(&lfb_misc);
}
device_initcall(lipton_rescue_fb_init);

/* A first checkpoint even if the embedded init cannot be executed. */
static int __init keemun_boot_checkpoint(void)
{
	if (!lfb_size)
		return 0;
	mutex_lock(&lfb_lock);
	if (!lfb_open_cnt && (lfb_font = find_font("VGA8x16"))) {
		lfb_base = memremap(lfb_phys, lfb_size, MEMREMAP_WB);
		if (lfb_base) {
			lfb_is_wb = true;
			dirty_y0 = LFB_H;
			dirty_y1 = 0;
			pr_info("Gyokuro: late init, waiting for Rescue Stage 1\n");
			do { } while (0); /* lfb_boot_log disabled */
			memunmap(lfb_base);
			lfb_base = NULL;
		}
	}
	mutex_unlock(&lfb_lock);
	return 0;
}
late_initcall_sync(keemun_boot_checkpoint);
