// SPDX-License-Identifier: GPL-2.0
/* vdecboost: venus (SM8250) without a kernel rebuild. Both off by default, changed through /sys/module/vdecboost/parameters:
 *  bw    extra DDR vote for the codec's own path, kB/s (the driver's table ends at 4K60; 0 = off)
 *  order 1 = pictures in decode order (display delay 0), read when a decoder starts
 *  stage 1 = one stage (bits and pixels of a picture together, as iris does on the Frame), 2 = two, 0 = the driver's choice
 *  mhz   codec clock, 0 = stock 444, up to 666 (the PLL ends at 2000 MHz): the clock table's top entry is replaced and MMCX + MX are held at
 *        level (384 = turbo) while the decoder runs. Only while the decoder is asleep (else -EBUSY: close the stream)
 *  hits, stages  decoder starts changed by order and by stage */
#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/interconnect.h>
#include <linux/platform_device.h>
#include <media/videobuf2-v4l2.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/clk-provider.h>
#include <linux/of.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <dt-bindings/power/qcom-rpmpd.h>
#define freq_tbl clk_freq_tbl	/* venus has its own struct of this name */
#include "clk-rcg.h"
#undef freq_tbl
#include "core.h"
#include "hfi_helper.h"

static struct device *vdev;
static struct icc_path *path;
static DEFINE_MUTEX(lock);
static unsigned int bw, hits, stage, stages;
static bool order;

static int bw_set(const char *val, const struct kernel_param *kp)
{
	unsigned int v;
	int ret = kstrtouint(val, 0, &v);

	if (ret)
		return ret;
	if (v > 8000000)
		return -ERANGE;
	mutex_lock(&lock);
	if (path)
		ret = icc_set_bw(path, v, 0);
	else if (v)
		ret = -ENODEV;
	if (!ret)
		bw = v;
	mutex_unlock(&lock);
	return ret;
}
static const struct kernel_param_ops bw_ops = { .set = bw_set, .get = param_get_uint };
module_param_cb(bw, &bw_ops, &bw, 0644);
module_param(order, bool, 0644);
module_param(hits, uint, 0444);
module_param(stage, uint, 0644);
module_param(stages, uint, 0444);

/* Clock: every request above 1098 MHz lands on the last entry of the source's table (PLL = 3 x codec clock) */
static const unsigned int rails[] = { RPMHPD_MX, RPMHPD_MMCX };
static struct platform_device *raild[ARRAY_SIZE(rails)];
static struct device_link *links[ARRAY_SIZE(rails)];
static const struct clk_freq_tbl *stock_tbl;
static struct clk_freq_tbl own_tbl[8];
static struct clk_rcg2 *rcg;
static struct clk *vclk;
static unsigned int mhz, level = 384;
module_param(level, uint, 0644);

static void rails_drop(void)
{
	int i;

	for (i = ARRAY_SIZE(rails) - 1; i >= 0; i--) {
		if (links[i])
			device_link_del(links[i]);
		links[i] = NULL;
		if (!raild[i])
			continue;
		if (raild[i]->dev.pm_domain) {
			pm_runtime_disable(&raild[i]->dev);
			pm_genpd_remove_device(&raild[i]->dev);
		}
		platform_device_unregister(raild[i]);
		raild[i] = NULL;
	}
}

/* One helper device per rail, a runtime PM supplier of the codec: on before it, off after it */
static int rails_take(void)
{
	struct of_phandle_args a = { .args_count = 1 };
	int i, ret = 0;

	a.np = of_find_compatible_node(NULL, NULL, "qcom,sm8250-rpmhpd");
	if (!a.np)
		return -ENODEV;
	for (i = 0; i < ARRAY_SIZE(rails) && !ret; i++) {
		struct platform_device *pd = platform_device_register_simple("vdecboost-rail", i, NULL, 0);

		if (IS_ERR(pd)) {
			ret = PTR_ERR(pd);
			break;
		}
		raild[i] = pd;
		a.args[0] = rails[i];
		ret = of_genpd_add_device(&a, &pd->dev);
		if (ret)
			break;
		pm_runtime_enable(&pd->dev);
		ret = dev_pm_genpd_set_performance_state(&pd->dev, level);
		if (ret)
			break;
		links[i] = device_link_add(vdev, &pd->dev, DL_FLAG_STATELESS | DL_FLAG_PM_RUNTIME);
		if (!links[i])
			ret = -EINVAL;
	}
	of_node_put(a.np);
	if (ret)
		rails_drop();
	return ret;
}

static int clock_find(void)
{
	struct clk_hw *hw;
	int n;

	vclk = clk_get(vdev, "vcodec0_core");
	if (IS_ERR(vclk))
		return PTR_ERR(vclk);
	for (hw = __clk_get_hw(vclk); hw; hw = clk_hw_get_parent(hw))
		if (!strcmp(clk_hw_get_name(hw), "video_cc_mvs0_clk_src"))
			break;
	if (!hw)
		goto bad;
	rcg = container_of(container_of(hw, struct clk_regmap, hw), struct clk_rcg2, clkr);
	stock_tbl = rcg->clk_freq_tbl;
	for (n = 0; stock_tbl[n].freq; n++) {
		if (n >= ARRAY_SIZE(own_tbl) - 1)
			goto bad;
		own_tbl[n] = stock_tbl[n];
	}
	if (n < 2 || stock_tbl[n - 1].freq != 1332000000)
		goto bad;
	return n - 1;
bad:
	rcg = NULL;
	clk_put(vclk);
	return -EINVAL;
}

static int top;		/* index of the table's last entry */

static int clock_apply(unsigned int v)
{
	int i, ret, r2;

	pm_runtime_disable(vdev);
	if (!pm_runtime_status_suspended(vdev)) {
		pm_runtime_enable(vdev);
		return -EBUSY;
	}
	ret = 0;
	if (v && !raild[0])
		ret = rails_take();
	if (ret)
		goto out;
	for (i = 0; i < ARRAY_SIZE(rails); i++)
		if (raild[i])
			pm_runtime_get_sync(&raild[i]->dev);
	own_tbl[top].freq = v * 3000000UL;
	rcg->clk_freq_tbl = v ? own_tbl : stock_tbl;
	ret = clk_set_rate(vclk, (v ?: 444) * 1000000UL);
	if (ret && v) {
		rcg->clk_freq_tbl = stock_tbl;
		r2 = clk_set_rate(vclk, 444000000);
		pr_err("vdecboost: %u MHz: %d, back to stock: %d\n", v, ret, r2);
		v = 0;
	}
	mhz = v;
	for (i = 0; i < ARRAY_SIZE(rails); i++)
		if (raild[i])
			pm_runtime_put_sync(&raild[i]->dev);
	if (!v)
		rails_drop();
	pr_info("vdecboost: codec clock %lu Hz\n", clk_get_rate(vclk));
out:
	pm_runtime_enable(vdev);
	return ret;
}

static int mhz_set(const char *val, const struct kernel_param *kp)
{
	unsigned int v;
	int ret = kstrtouint(val, 0, &v);

	if (ret)
		return ret;
	if (v && (v < 444 || v > 666))
		return -ERANGE;
	mutex_lock(&lock);
	ret = rcg ? clock_apply(v) : -ENODEV;
	mutex_unlock(&lock);
	return ret;
}
static const struct kernel_param_ops mhz_ops = { .set = mhz_set, .get = param_get_uint };
module_param_cb(mhz, &mhz_ops, &mhz, 0644);

/* vdec_start_streaming(q, count): the properties are set further down in it, once per decoder start */
static int on_start(struct kprobe *p, struct pt_regs *regs)
{
	struct vb2_queue *q = (struct vb2_queue *)regs->regs[0];
	struct venus_inst *inst;

	if (!READ_ONCE(order) || !q || q->type != V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE)
		return 0;
	inst = vb2_get_drv_priv(q);
	if (!inst || !inst->core || inst->core->dev != vdev ||
	    inst->session_type != VIDC_SESSION_TYPE_DEC ||
	    inst->codec_state != VENUS_DEC_STATE_DEINIT)
		return 0;
	inst->controls.dec.display_delay = 0;
	inst->controls.dec.display_delay_enable = 1;
	hits++;
	return 0;
}
static struct kprobe kp = { .symbol_name = "vdec_start_streaming", .pre_handler = on_start };

/* hfi_session_set_property(inst, ptype, pdata): the work mode on its way to the firmware */
static int on_prop(struct kprobe *p, struct pt_regs *regs)
{
	struct venus_inst *inst = (struct venus_inst *)regs->regs[0];
	struct hfi_video_work_mode *wm = (void *)regs->regs[2];
	unsigned int v = READ_ONCE(stage);

	if ((u32)regs->regs[1] != HFI_PROPERTY_PARAM_WORK_MODE || (v != 1 && v != 2) || !wm ||
	    !inst || !inst->core || inst->core->dev != vdev ||
	    inst->session_type != VIDC_SESSION_TYPE_DEC)
		return 0;
	wm->video_work_mode = v == 1 ? VIDC_WORK_MODE_1 : VIDC_WORK_MODE_2;
	stages++;
	return 0;
}
static struct kprobe kp2 = { .symbol_name = "hfi_session_set_property", .pre_handler = on_prop };

static int __init vb_init(void)
{
	int ret;

	vdev = bus_find_device_by_name(&platform_bus_type, NULL, "aa00000.video-codec");
	if (!vdev)
		return -ENODEV;
	path = of_icc_get(vdev, "video-mem");
	if (IS_ERR_OR_NULL(path)) {
		ret = path ? PTR_ERR(path) : -ENODEV;
		goto put;
	}
	ret = register_kprobe(&kp);
	if (ret) {
		pr_err("vdecboost: vdec_start_streaming: %d\n", ret);
		icc_put(path);
		goto put;
	}
	ret = register_kprobe(&kp2);
	if (ret) {
		pr_err("vdecboost: hfi_session_set_property: %d\n", ret);
		unregister_kprobe(&kp);
		icc_put(path);
		goto put;
	}
	top = clock_find();
	if (top < 0)
		pr_err("vdecboost: clock not recognised (%d), mhz is off\n", top);
	pr_info("vdecboost: ready\n");
	return 0;
put:
	path = NULL;
	put_device(vdev);
	return ret;
}

static void __exit vb_exit(void)
{
	/* the table must not point into this module any more: wait for the decoder to go to sleep */
	while (mhz && clock_apply(0))
		msleep(200);
	if (rcg)
		clk_put(vclk);
	unregister_kprobe(&kp2);
	unregister_kprobe(&kp);
	icc_set_bw(path, 0, 0);
	icc_put(path);
	put_device(vdev);
}
module_init(vb_init);
module_exit(vb_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("SM8250 Venus decoder: DDR vote and decode order switches");
