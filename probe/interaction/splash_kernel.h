/* SPDX-License-Identifier: Apache-2.0 */
/* Built into the isolated X720 RAM probe only. No display register writes. */
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include "splash.c"

#include <linux/workqueue.h>
#include "pulse.c"
#include "cap_input.h"
static atomic_t capsule_frames = ATOMIC_INIT(0);
static void capsule_tick(struct work_struct *);
static DECLARE_DELAYED_WORK(capsule_work, capsule_tick);
static void capsule_tick(struct work_struct *work)
{
	unsigned int x,y,f=atomic_read(&cap_dot);
	u8 line[145*3];
	void __iomem *p=ioremap(0x905000,0x100), *fb;
	if (!p) return;
	if (readl(p)!=((1920U<<16)|1080U) || readl(p+0x14)!=0x83400000 ||
	    (readl(p+0x24)&0xffff)!=3240 || readl(p+0x30)!=0x2243f ||
	    readl(p+0x38)!=0x80000000) {
		iounmap(p);
		return;
	}
	iounmap(p);
	fb=ioremap_wc(0x83400000+1228*3240+468*3,24*3240+sizeof(line));
	if (!fb) return;
	for (y=0;y<25;y++) {
		for (x=0;x<145;x++)
			memset(line+3*x,capsule_pulse(x+468,y+1228,f),3);
		memcpy_toio(fb+y*3240,line,sizeof(line));
	}
	wmb();
	iounmap(fb);
	if (atomic_inc_return(&capsule_frames)<350)
		schedule_delayed_work(&capsule_work,msecs_to_jiffies(100));
}

static char capsule_status[128] = "inactive";

static ssize_t capsule_show(struct kobject *k, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "frames=%d dev=%d mask=%x p=%d up=%d down=%d tap=%d\n",
		atomic_read(&capsule_frames), atomic_read(&cap_attached), atomic_read(&cap_types),
		atomic_read(&cap_hits[0]), atomic_read(&cap_hits[1]), atomic_read(&cap_hits[2]),
		atomic_read(&cap_hits[3]));
}
static struct kobj_attribute capsule_attr = __ATTR(capsule_display, 0444, capsule_show, NULL);

static int __init capsule_display_init(void)
{
	static const u32 pipes[] = {0x15000,0x5000,0x25000,0x7000,0x17000,0x9000,
				    0xb000,0x19000,0x1b000,0x27000};
	struct device_node *np;
	struct resource r;
	unsigned int i, x, y;
	static u8 line[4352];
	const u32 size = (1920U << 16) | 1080U;

	if (!of_machine_is_compatible("leeco,zl1-dvt1"))
		return 0;
	np = of_find_node_by_path("/reserved-memory/memory@83400000");
	if (!np || !of_property_read_bool(np, "no-map") ||
	    of_address_to_resource(np, 0, &r) ||
	    r.start != 0x83400000 || resource_size(&r) != 0x2400000) {
		of_node_put(np);
		return -EINVAL;
	}
	of_node_put(np);
	for (i = 0; i < ARRAY_SIZE(pipes); i++) {
		void __iomem *p = ioremap(0x900000 + pipes[i], 0x100);
		void __iomem *fb;
		u32 addr, pitch, fmt, cpp, dim, op;
		if (!p)
			continue;
		dim = readl(p);
		addr = readl(p + 0x14);
		pitch = readl(p + 0x24) & 0xffff;
		fmt = readl(p + 0x30);
		op = readl(p + 0x38);
		iounmap(p);
		if (dim != size)
			continue;
		cpp = ((fmt >> 9) & 3) + 1;
		snprintf(capsule_status, sizeof(capsule_status),
			 "pipe=%x base=%08x stride=%u fmt=%08x op=%08x",
			 pipes[i], addr, pitch, fmt, op);
		if (addr != 0x83400000 || pipes[i] != 0x5000 ||
		    pitch != 3240 || fmt != 0x2243f || op != 0x80000000 ||
		    (cpp != 3 && cpp != 4) ||
		    (pitch != 1080 * cpp && pitch != 1088 * cpp))
			continue;
		/* LK uses 0x83400000, but stock DT reserves page 0 for DFPS.
		 * Do not map that page. Leave the first two scanlines alone. */
		fb = ioremap_wc(addr + 4096, pitch * 1920 - 4096);
		if (!fb)
			break;
		for (y = 2; y < 1920; ++y) {
			for (x = 0; x < 1080; ++x) {
				u8 l = capsule_luma(x, y);
				line[x*cpp] = line[x*cpp+1] = line[x*cpp+2] = l;
				if (cpp == 4)
					line[x*cpp+3] = 255;
			}
			memcpy_toio(fb + (y*pitch - 4096), line, 1080*cpp);
		}
		wmb();
		iounmap(fb);
		strlcat(capsule_status, " drawn", sizeof(capsule_status));
		if (input_register_handler(&cap_input))
			return -ENODEV;
		schedule_delayed_work(&capsule_work,msecs_to_jiffies(100));
		break;
	}
	return sysfs_create_file(kernel_kobj, &capsule_attr.attr);
}
late_initcall_sync(capsule_display_init);
