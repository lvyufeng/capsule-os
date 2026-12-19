/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/io.h>
#include <linux/of_address.h>
#include <linux/kobject.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include "cap_input.h"

static DEFINE_MUTEX(ui_lock);
static void __iomem *ui_pipe, *ui_fb;
static atomic_t ui_reads;
static struct {
	u16 x, y, w, h;
	u8 pixels[16384];
} tile;
static u8 ui_line[3240];

static bool ui_valid(void)
{
	return readl(ui_pipe) == ((1920U << 16) | 1080U) &&
		readl(ui_pipe + 0x14) == 0x83400000 &&
		(readl(ui_pipe + 0x24) & 0xffff) == 3240 &&
		readl(ui_pipe + 0x30) == 0x2243f &&
		readl(ui_pipe + 0x38) == 0x80000000;
}

static ssize_t ui_read(struct file *f, char __user *buf, size_t n, loff_t *pos)
{
	int state[] = { atomic_read(&cap_xy), atomic_read(&cap_dot) };

	if (n != sizeof(state))
		return -EINVAL;
	if (copy_to_user(buf, state, n))
		return -EFAULT;
	atomic_inc(&ui_reads);
	return n;
}

static ssize_t ui_write(struct file *f, const char __user *buf, size_t n, loff_t *pos)
{
	int x, y;
	ssize_t ret = -EINVAL;

	if (n < 9 || n > sizeof(tile))
		return -EINVAL;
	mutex_lock(&ui_lock);
	if (copy_from_user(&tile, buf, n)) {
		ret = -EFAULT;
		goto out;
	}
	if (!tile.w || !tile.h || tile.x + tile.w > 1080 ||
	    tile.y < 2 || tile.y + tile.h > 1920 ||
	    n != 8 + (size_t)tile.w * tile.h)
		goto out;
	if (!ui_valid()) {
		ret = -ENODEV;
		goto out;
	}
	for (y = 0; y < tile.h; y++) {
		unsigned int offset = (tile.y + y) * 3240 + tile.x * 3 - 4096;

		for (x = 0; x < tile.w; x++)
			memset(ui_line + x*3, tile.pixels[y*tile.w+x], 3);
		memcpy_toio(ui_fb + offset, ui_line, tile.w * 3);
	}
	wmb();
	atomic_inc(&cap_draws);
	ret = n;
out:
	mutex_unlock(&ui_lock);
	return ret;
}

static const struct file_operations ui_ops = {
	.open = nonseekable_open, .read = ui_read, .write = ui_write,
};
static struct miscdevice ui_dev = {
	.minor = MISC_DYNAMIC_MINOR, .name = "capui", .mode = 0600, .fops = &ui_ops,
};
static ssize_t ui_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{
	return sysfs_emit(buf, "reads=%d writes=%d dev=%d mask=%x samples=%d keys=%d\n",
		atomic_read(&ui_reads), atomic_read(&cap_draws), atomic_read(&cap_attached),
		atomic_read(&cap_types), atomic_read(&cap_samples),
		atomic_read(&cap_hits[0])+atomic_read(&cap_hits[1])+atomic_read(&cap_hits[2]));
}
static struct kobj_attribute ui_attr = __ATTR(capsule_display, 0444, ui_show, NULL);

static int __init capsule_ui_init(void)
{
	struct device_node *np;
	struct resource r;
	int ret = -ENODEV;

	if (!of_machine_is_compatible("leeco,zl1-dvt1"))
		return ret;
	np = of_find_node_by_path("/reserved-memory/memory@83400000");
	if (!np || !of_property_read_bool(np, "no-map") ||
	    of_address_to_resource(np, 0, &r) || r.start != 0x83400000 ||
	    resource_size(&r) != 0x2400000) {
		of_node_put(np);
		return ret;
	}
	of_node_put(np);
	ui_pipe = ioremap(0x905000, 0x100);
	if (!ui_pipe)
		return -ENOMEM;
	if (!ui_valid())
		goto pipe;
	ui_fb = ioremap_wc(r.start + 4096, 3240*1920-4096);
	if (!ui_fb)
		goto pipe;
	ret = input_register_handler(&cap_input);
	if (ret)
		goto fb;
	ret = misc_register(&ui_dev);
	if (ret)
		goto input;
	ret = sysfs_create_file(kernel_kobj, &ui_attr.attr);
	if (!ret)
		return 0;
	misc_deregister(&ui_dev);
input:
	input_unregister_handler(&cap_input);
fb:
	iounmap(ui_fb);
pipe:
	iounmap(ui_pipe);
	return ret;
}
late_initcall_sync(capsule_ui_init);
