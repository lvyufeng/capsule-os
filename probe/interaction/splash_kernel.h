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
/* Redraw only the previous cursor, new cursor and changed indicators. */
static void cap_rect(void __iomem *fb, int cx, int cy, int rx, int ry,
		     int point, int dot)
{
	u8 line[145 * 3];
	int left = max(0, cx - rx), right = min(1079, cx + rx);
	int x, y;

	if (rx > 72 || left > right)
		return;
	for (y = max(2, cy - ry); y <= min(1919, cy + ry); y++) {
		for (x = left; x <= right; x++) {
			u8 l = capsule_luma(x, y);

			if (x >= 468 && x <= 612 && y >= 1228 && y <= 1252)
				l = capsule_pulse(x, y, dot);
			if (point >= 0) {
				int dx = x - (point & 0xffff), dy = y - (point >> 16);
				int d = dx * dx + dy * dy;

				if ((d >= 48*48 && d <= 54*54) || d <= 8*8)
					l = l > 130 ? 0 : 255;
				else if (d >= 60*60 && d <= 62*62)
					l = l > 130 ? 24 : 160;
			}
			memset(line + (x-left)*3, l, 3);
		}
		memcpy_toio(fb + (y*3240 + left*3 - 4096), line, (right-left+1)*3);
	}
}

static void capsule_tick(struct work_struct *work)
{
	static int last = -1, last_dot = -1;
	int point = atomic_read(&cap_xy), dot = atomic_read(&cap_dot);
	void __iomem *p, *fb;

	if (point == last && dot == last_dot)
		goto again;
	p = ioremap(0x905000, 0x100);
	if (!p) return;
	if (readl(p)!=((1920U<<16)|1080U) || readl(p+0x14)!=0x83400000 ||
	    (readl(p+0x24)&0xffff)!=3240 || readl(p+0x30)!=0x2243f ||
	    readl(p+0x38)!=0x80000000) {
		iounmap(p);
		return;
	}
	iounmap(p);
	fb = ioremap_wc(0x83401000, 3240*1920-4096);
	if (!fb) return;
	if (last >= 0)
		cap_rect(fb, last & 0xffff, last >> 16, 62, 62, point, dot);
	if (dot != last_dot)
		cap_rect(fb, 540, 1240, 72, 12, point, dot);
	if (point >= 0) {
		cap_rect(fb, point & 0xffff, point >> 16, 62, 62, point, dot);
		atomic_inc(&cap_draws);
	}
	wmb();
	iounmap(fb);
	last = point;
	last_dot = dot;
again:
	if (atomic_inc_return(&capsule_frames) < 1094)
		schedule_delayed_work(&capsule_work, msecs_to_jiffies(32));
}

static char capsule_status[128] = "inactive";

static ssize_t capsule_show(struct kobject *k, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "frames=%d dev=%d mask=%x p=%d up=%d down=%d tap=%d samples=%d draws=%d\n",
		atomic_read(&capsule_frames), atomic_read(&cap_attached), atomic_read(&cap_types),
		atomic_read(&cap_hits[0]), atomic_read(&cap_hits[1]), atomic_read(&cap_hits[2]),
		atomic_read(&cap_hits[3]), atomic_read(&cap_samples), atomic_read(&cap_draws));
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
