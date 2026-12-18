// SPDX-License-Identifier: GPL-2.0-only
/*
 * LiptonKernel Universal Cross-ROM Display Overclocking Engine (Peridot / SM8635)
 *
 * Patches the live kernel Device Tree (OF) strictly BEFORE any ROM's vendor
 * msm_drm.ko probes, so every AOSP / HyperOS ROM keeps its own untouched
 * msm_drm.ko, vendor_dlkm, vendor_boot, and dtbo with zero KMI/ABI drift.
 *
 * Disabled by default (lipton.disp_oc=0) so compatible universal builds boot
 * 100% stock 60/90/120 Hz unless explicitly opted in via kernel cmdline or
 * bootconfig (e.g. lipton.disp_oc=144).
 *
 * Copyright (C) 2026 LiptonKernel
 */

#define pr_fmt(fmt) "lipton_disp_oc: " fmt

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/moduleparam.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/string.h>

#define LIPTON_OC_MIN_FPS	130U
#define LIPTON_OC_MAX_FPS	144U
#define QCOM_DSI_PKT_HDR_LEN	7U

/* Runtime opt-in parameters (set via kernel cmdline / bootconfig) */
static unsigned int target_fps;
static unsigned int prefer_oc;
static unsigned int vidtrim_en = 1;

/* Read-only telemetry exposed under /sys/module/lipton_disp_oc/parameters/ */
static unsigned int active;
static char applied_panel[48] = "none";
static unsigned long applied_clk_hz;
static unsigned int applied_hbp;
static unsigned int vidtrim_patched;
static unsigned int gamma_patched;
static unsigned int sde_tuned;

module_param(target_fps, uint, 0444);
MODULE_PARM_DESC(target_fps, "Requested universal display OC target FPS (0=off, 130..144)");
module_param(prefer_oc, uint, 0444);
MODULE_PARM_DESC(prefer_oc, "1 = place OC FPS first in dfps-list as DRM_MODE_TYPE_PREFERRED");
module_param(vidtrim_en, uint, 0444);
MODULE_PARM_DESC(vidtrim_en, "1 = patch NT37706 high-speed trim into DT on-command on N16T PA");
module_param(active, uint, 0444);
MODULE_PARM_DESC(active, "1 = live DT display OC profile successfully applied");
module_param_string(applied_panel, applied_panel, sizeof(applied_panel), 0444);
module_param(applied_clk_hz, ulong, 0444);
module_param(applied_hbp, uint, 0444);
module_param(vidtrim_patched, uint, 0444);
module_param(gamma_patched, uint, 0444);
module_param(sde_tuned, uint, 0444);

static int __init lipton_disp_oc_setup(char *str)
{
	unsigned int val = 0;

	if (!str || kstrtouint(str, 10, &val))
		return 0;
	target_fps = val;
	return 1;
}
__setup("lipton.disp_oc=", lipton_disp_oc_setup);

static int __init lipton_disp_oc_prefer_setup(char *str)
{
	unsigned int val = 0;

	if (!str || kstrtouint(str, 10, &val))
		return 0;
	prefer_oc = val ? 1U : 0U;
	return 1;
}
__setup("lipton.disp_oc_prefer=", lipton_disp_oc_prefer_setup);

static int __init lipton_disp_oc_vidtrim_setup(char *str)
{
	unsigned int val = 0;

	if (!str || kstrtouint(str, 10, &val))
		return 0;
	vidtrim_en = val ? 1U : 0U;
	return 1;
}
__setup("lipton.disp_oc_vidtrim=", lipton_disp_oc_vidtrim_setup);

static int lipton_of_set_prop(struct device_node *np, const char *name,
			      const void *val, int len)
{
	struct property *prop;

	prop = kzalloc(sizeof(*prop), GFP_KERNEL);
	if (!prop)
		return -ENOMEM;

	prop->name = kstrdup(name, GFP_KERNEL);
	if (!prop->name) {
		kfree(prop);
		return -ENOMEM;
	}

	if (len > 0 && val) {
		prop->value = kmemdup(val, len, GFP_KERNEL);
		if (!prop->value) {
			kfree(prop->name);
			kfree(prop);
			return -ENOMEM;
		}
		prop->length = len;
	} else {
		prop->value = NULL;
		prop->length = 0;
	}

	return of_update_property(np, prop);
}

static int lipton_of_set_u32(struct device_node *np, const char *name, u32 v)
{
	__be32 be = cpu_to_be32(v);

	return lipton_of_set_prop(np, name, &be, sizeof(be));
}

static void lipton_of_del_prop(struct device_node *np, const char *name)
{
	struct property *prop = of_find_property(np, name, NULL);

	if (prop)
		of_remove_property(np, prop);
}

/*
 * Verified RB12 high-speed NT37706 oscillator trim sequence for CSOT 42_02_0a
 * (N16T_PANEL_PA). Inserted in standard 7-byte QCOM DT DSI packet framing
 * immediately before Sleep Out (11 00), while Page 1 C3[0x04] and C3[0x09]
 * are updated from 0x0A to 0xEA.
 */
struct nt37706_dcs_cmd {
	u8 len;
	u8 data[6];
};

static const struct nt37706_dcs_cmd nt37706_trim_cmds[] = {
	{ 2, { 0x2F, 0x00 } },
	{ 5, { 0xFF, 0xAA, 0x55, 0xA5, 0x80 } },
	{ 2, { 0x6F, 0x07 } },
	{ 2, { 0xF8, 0x4D } },
	{ 2, { 0x6F, 0x23 } },
	{ 2, { 0xF8, 0x4D } },
	{ 2, { 0x6F, 0x47 } },
	{ 2, { 0xF2, 0x21 } },
	{ 2, { 0x6F, 0x09 } },
	{ 3, { 0xF8, 0x76, 0x03 } },
	{ 2, { 0x6F, 0x19 } },
	{ 3, { 0xF8, 0x76, 0x03 } },
	{ 2, { 0x6F, 0x25 } },
	{ 3, { 0xF8, 0x6B, 0x03 } },
	{ 2, { 0x6F, 0x35 } },
	{ 3, { 0xF8, 0x6B, 0x03 } },
	{ 5, { 0xFF, 0xAA, 0x55, 0xA5, 0x81 } },
	{ 2, { 0x6F, 0x3C } },
	{ 2, { 0xF5, 0x04 } },
	{ 6, { 0xF0, 0x55, 0xAA, 0x52, 0x08, 0x01 } },
};

static int lipton_patch_nt37706_on_cmd(struct device_node *timing_np)
{
	const u8 *src;
	int src_len = 0;
	u32 pos = 0;
	u32 prev_dlen = 0;
	const u8 *prev_pay = NULL;
	int c3_off1 = -1, c3_off2 = -1, slp_off = -1;
	u32 extra_bytes = 0, out_len, out_pos = 0, k;
	u8 *dst;
	int rc;

	src = of_get_property(timing_np, "qcom,mdss-dsi-on-command", &src_len);
	if (!src || src_len < (int)QCOM_DSI_PKT_HDR_LEN)
		return -ENOENT;

	/* Validate exact packet framing and match NT37706 signature */
	while (pos < (u32)src_len) {
		u32 dlen, pkt_len;
		const u8 *pay;

		if ((u32)src_len - pos < QCOM_DSI_PKT_HDR_LEN)
			return -EINVAL;
		dlen = ((u32)src[pos + 5] << 8) | src[pos + 6];
		pkt_len = QCOM_DSI_PKT_HDR_LEN + dlen;
		if (pkt_len > (u32)src_len - pos)
			return -EINVAL;

		pay = src + pos + QCOM_DSI_PKT_HDR_LEN;
		if (dlen == 2 && pay[0] == 0xC3 && pay[1] == 0x0A &&
		    prev_pay && prev_dlen == 2 && prev_pay[0] == 0x6F) {
			if (prev_pay[1] == 0x04 && c3_off1 < 0)
				c3_off1 = (int)(pos + QCOM_DSI_PKT_HDR_LEN + 1);
			else if (prev_pay[1] == 0x09 && c3_off2 < 0)
				c3_off2 = (int)(pos + QCOM_DSI_PKT_HDR_LEN + 1);
		} else if (dlen == 2 && pay[0] == 0x11 && pay[1] == 0x00 &&
			   slp_off < 0) {
			slp_off = (int)pos;
		}

		prev_pay = pay;
		prev_dlen = dlen;
		pos += pkt_len;
	}

	if (c3_off1 < 0 || c3_off2 < 0 || slp_off < 0 ||
	    !(c3_off1 < c3_off2 && c3_off2 < slp_off)) {
		pr_warn("NT37706 on-command signature mismatch (c3_1=%d c3_2=%d slp=%d); skipping trim\n",
			c3_off1, c3_off2, slp_off);
		return -EINVAL;
	}

	for (k = 0; k < ARRAY_SIZE(nt37706_trim_cmds); k++)
		extra_bytes += QCOM_DSI_PKT_HDR_LEN + nt37706_trim_cmds[k].len;

	out_len = (u32)src_len + extra_bytes;
	dst = kmalloc(out_len, GFP_KERNEL);
	if (!dst)
		return -ENOMEM;

	memcpy(dst, src, slp_off);
	dst[c3_off1] = 0xEA;
	dst[c3_off2] = 0xEA;
	out_pos = slp_off;

	for (k = 0; k < ARRAY_SIZE(nt37706_trim_cmds); k++) {
		u8 clen = nt37706_trim_cmds[k].len;

		dst[out_pos + 0] = 0x39; /* MIPI_DSI_DCS_LONG_WRITE */
		dst[out_pos + 1] = 0x00;
		dst[out_pos + 2] = 0x00;
		dst[out_pos + 3] = 0x00; /* last_command = true */
		dst[out_pos + 4] = 0x00; /* post_wait_ms = 0 */
		dst[out_pos + 5] = 0x00;
		dst[out_pos + 6] = clen;
		memcpy(dst + out_pos + QCOM_DSI_PKT_HDR_LEN,
		       nt37706_trim_cmds[k].data, clen);
		out_pos += QCOM_DSI_PKT_HDR_LEN + clen;
	}

	memcpy(dst + out_pos, src + slp_off, src_len - slp_off);
	rc = lipton_of_set_prop(timing_np, "qcom,mdss-dsi-on-command",
				dst, out_len);
	kfree(dst);
	return rc;
}

static void lipton_patch_gamma_2f00(struct device_node *timing_np)
{
	static const u8 cmd_2f00[9] = {
		0x39, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x2F, 0x00
	};
	int rc1 = 0, rc2 = 0;

	if (of_find_property(timing_np, "mi,mdss-dsi-fps-90-gamma-command", NULL))
		rc1 = lipton_of_set_prop(timing_np,
					 "mi,mdss-dsi-fps-90-gamma-command",
					 cmd_2f00, sizeof(cmd_2f00));
	if (of_find_property(timing_np, "mi,mdss-dsi-fps-60-gamma-command", NULL))
		rc2 = lipton_of_set_prop(timing_np,
					 "mi,mdss-dsi-fps-60-gamma-command",
					 cmd_2f00, sizeof(cmd_2f00));
	if (!rc1 && !rc2)
		gamma_patched = 1;
}

static bool lipton_cmdline_selects_panel(const char *node_name)
{
	const char *p, *end, *m;

	if (!saved_command_line)
		return true;
	p = strstr(saved_command_line, "msm_drm.dsi_display0=");
	if (!p)
		return true;
	p += strlen("msm_drm.dsi_display0=");
	end = strchr(p, ' ');
	m = strstr(p, node_name);
	return m && (!end || m < end);
}

static int lipton_patch_panel(struct device_node *panel_np,
			      const char *tag, bool is_pa, u32 fps)
{
	struct device_node *timings_np, *timing0_np;
	u32 width = 0, height = 0, orig_fps = 0, orig_clk = 0;
	u32 hbp = 0, hpw = 0, hfp = 0, vbp = 0, vfp = 0, vpw = 0;
	u64 new_clk;
	u32 new_hbp;
	__be32 dfps_be[4];
	int rc;

	timings_np = of_get_child_by_name(panel_np,
					  "qcom,mdss-dsi-display-timings");
	if (!timings_np)
		return -ENOENT;

	timing0_np = NULL;
	for_each_child_of_node(timings_np, timing0_np) {
		if (of_node_name_eq(timing0_np, "timing"))
			break;
	}
	if (!timing0_np)
		timing0_np = of_get_next_child(timings_np, NULL);
	of_node_put(timings_np);
	if (!timing0_np)
		return -ENOENT;

	if (of_property_read_u32(timing0_np, "qcom,mdss-dsi-panel-width", &width) ||
	    of_property_read_u32(timing0_np, "qcom,mdss-dsi-panel-height", &height) ||
	    of_property_read_u32(timing0_np, "qcom,mdss-dsi-panel-framerate", &orig_fps) ||
	    of_property_read_u32(timing0_np, "qcom,mdss-dsi-panel-clockrate", &orig_clk) ||
	    of_property_read_u32(timing0_np, "qcom,mdss-dsi-h-back-porch", &hbp) ||
	    of_property_read_u32(timing0_np, "qcom,mdss-dsi-h-pulse-width", &hpw) ||
	    of_property_read_u32(timing0_np, "qcom,mdss-dsi-h-front-porch", &hfp) ||
	    of_property_read_u32(timing0_np, "qcom,mdss-dsi-v-back-porch", &vbp) ||
	    of_property_read_u32(timing0_np, "qcom,mdss-dsi-v-front-porch", &vfp) ||
	    of_property_read_u32(timing0_np, "qcom,mdss-dsi-v-pulse-width", &vpw)) {
		of_node_put(timing0_np);
		return -EINVAL;
	}

	/* Fail closed on unexpected geometry */
	if (width != 1220 || height != 2712 || orig_fps != 120 || orig_clk < 900000000U) {
		pr_warn("[%s] unexpected stock timing (%ux%u@%u clk=%u); refusing OC\n",
			tag, width, height, orig_fps, orig_clk);
		of_node_put(timing0_np);
		return -EINVAL;
	}

	if (is_pa && hbp == 80 && hpw == 16 && hfp == 10 &&
	    (height + vbp + vfp + vpw) == 2784 && orig_clk == 1087000000U) {
		/*
		 * Verified RB12 reduced blanking (H_tot 432 -> 400, V_tot 2784):
		 * 30 bpp / 4 lanes = 7.5 bits/pclk + 4nm SSC compensation.
		 * At 144 Hz: clk = 1,205,581,248 Hz; VFP @ 60 Hz = 6682 (< 6960).
		 */
		u64 unspread = (400ULL * 2784ULL * (u64)fps * 15ULL) >> 1;

		new_hbp = 48;
		new_clk = (div64_u64(unspread * 1172093024ULL + 584640000ULL,
				     1169280000ULL) + 8ULL) & ~15ULL;
	} else {
		new_hbp = hbp;
		new_clk = (div64_u64((u64)orig_clk * fps + 60ULL, 120ULL) + 8ULL) & ~15ULL;
	}

	if (prefer_oc) {
		dfps_be[0] = cpu_to_be32(fps);
		dfps_be[1] = cpu_to_be32(120);
		dfps_be[2] = cpu_to_be32(90);
		dfps_be[3] = cpu_to_be32(60);
	} else {
		dfps_be[0] = cpu_to_be32(60);
		dfps_be[1] = cpu_to_be32(120);
		dfps_be[2] = cpu_to_be32(90);
		dfps_be[3] = cpu_to_be32(fps);
	}

	rc = lipton_of_set_prop(panel_np, "qcom,dsi-supported-dfps-list",
				dfps_be, sizeof(dfps_be));
	if (rc)
		goto out;

	rc = lipton_of_set_u32(timing0_np, "qcom,mdss-dsi-panel-framerate", fps);
	if (rc)
		goto out;

	if (new_hbp != hbp) {
		rc = lipton_of_set_u32(timing0_np, "qcom,mdss-dsi-h-back-porch", new_hbp);
		if (rc)
			goto out;
	}

	rc = lipton_of_set_u32(timing0_np, "qcom,mdss-dsi-panel-clockrate", (u32)new_clk);
	if (rc)
		goto out;

	/* Force stock dsi_phy.c auto-calculation for the new high-band bit clock */
	lipton_of_del_prop(timing0_np, "qcom,mdss-dsi-panel-phy-timings");
	lipton_of_del_prop(timing0_np, "qcom,mdss-dsi-panel-timings-phy-v2");

	/* Disable RSC solver stalls in stock msm_drm.ko */
	lipton_of_set_prop(timing0_np, "qcom,disable-rsc-solver", NULL, 0);

	if (is_pa && vidtrim_en) {
		if (!lipton_patch_nt37706_on_cmd(timing0_np))
			vidtrim_patched = 1;
		lipton_patch_gamma_2f00(timing0_np);
	}

	strscpy(applied_panel, tag, sizeof(applied_panel));
	applied_clk_hz = (unsigned long)new_clk;
	applied_hbp = new_hbp;
	active = 1;

	pr_info("applied universal %u Hz OC on %s (HBP %u->%u, clk %u->%llu Hz, vidtrim=%u, gamma2f00=%u, prefer=%u)\n",
		fps, tag, hbp, new_hbp, orig_clk, new_clk,
		vidtrim_patched, gamma_patched, prefer_oc);

out:
	of_node_put(timing0_np);
	return rc;
}

static void lipton_tune_sde_mdp(void)
{
	struct device_node *mdp_np;
	static const char clk_ff[] = "1.15";

	mdp_np = of_find_compatible_node(NULL, NULL, "qcom,sde-kms");
	if (!mdp_np)
		return;

	/*
	 * Promote MDP_CLK to 600 MHz at 144 Hz (489.1 * 1.15 = 562.5 > 514 MHz)
	 * while keeping 60 Hz (342 MHz) and 120 Hz (514 MHz) at stock OPPs.
	 */
	if (!lipton_of_set_prop(mdp_np, "qcom,sde-core-clk-ff",
				clk_ff, sizeof(clk_ff)))
		sde_tuned = 1;

	/* Disable FAL10 uidle in stock sde_hw_catalog to prevent 144 Hz underruns */
	lipton_of_del_prop(mdp_np, "qcom,sde-uidle-off");
	lipton_of_del_prop(mdp_np, "qcom,sde-uidle-size");

	of_node_put(mdp_np);
	pr_info("tuned qcom,sde-kms DT (core-clk-ff=%s, uidle disabled)\n", clk_ff);
}

static int __init lipton_disp_oc_init(void)
{
	static const struct {
		const char *dt_name;
		const char *tag;
		bool is_pa;
	} panels[] = {
		{ "qcom,mdss_dsi_n16t_42_02_0a_dsc_vid", "n16t_42_02_0a_pa", true  },
		{ "qcom,mdss_dsi_n16t_36_0f_0b_dsc_vid", "n16t_36_0f_0b_pb", false },
		{ "qcom,mdss_dsi_n16t_42_0a_0c_dsc_vid", "n16t_42_0a_0c_pc", false },
	};
	u32 fps;
	int i, patched = 0;

	if (!target_fps)
		return 0;

	fps = clamp_t(u32, target_fps, LIPTON_OC_MIN_FPS, LIPTON_OC_MAX_FPS);
	if (fps != target_fps) {
		pr_info("clamped requested lipton.disp_oc=%u -> %u Hz\n",
			target_fps, fps);
		target_fps = fps;
	}

	for (i = 0; i < ARRAY_SIZE(panels); i++) {
		struct device_node *np;

		if (!lipton_cmdline_selects_panel(panels[i].dt_name))
			continue;

		np = of_find_node_by_name(NULL, panels[i].dt_name);
		if (!np)
			continue;

		if (!lipton_patch_panel(np, panels[i].tag, panels[i].is_pa, fps))
			patched++;
		of_node_put(np);
	}

	if (patched > 0)
		lipton_tune_sde_mdp();
	else
		pr_warn("lipton.disp_oc=%u requested, but no supported Peridot panel DT node matched\n",
			fps);

	return 0;
}
device_initcall(lipton_disp_oc_init);
