/* kpdbg.c - kprobe on meson_vclk_set_rate_exclusive to log requested rates */
#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/kernel.h>

static int kp_pre(struct kprobe *p, struct pt_regs *regs)
{
	pr_info("kpdbg: id=%u rate_khz=%u\n", (unsigned int)regs->ARM_r1,
		(unsigned int)regs->ARM_r2);
	return 0;
}

static void kp_post(struct kprobe *p, struct pt_regs *regs, unsigned long flags)
{
	pr_info("kpdbg: ret=%ld\n", (long)regs->ARM_r0);
}

static struct kprobe kp = {
	.symbol_name = "meson_vclk_set_rate_exclusive",
	.pre_handler = kp_pre,
	.post_handler = kp_post,
};

static int __init kpdbg_init(void)
{
	int ret = register_kprobe(&kp);
	pr_info("kpdbg: register_kprobe=%d\n", ret);
	return 0;
}

static void __exit kpdbg_exit(void)
{
	unregister_kprobe(&kp);
	pr_info("kpdbg: unloaded\n");
}

module_init(kpdbg_init);
module_exit(kpdbg_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("kprobe meson vclk rate");
