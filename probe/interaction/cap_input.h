/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/input.h>
#include <linux/slab.h>

static atomic_t cap_hits[4], cap_attached, cap_dot = ATOMIC_INIT(1);
static atomic_t cap_types;

static void cap_event(struct input_handle *h, unsigned int type, unsigned int code, int value)
{
	int n;
	if (type == EV_ABS && code == ABS_MT_TRACKING_ID && value >= 0)
		n = 3;
	else if (type == EV_KEY && value == 1) {
		switch (code) {
		case KEY_POWER: n = 0; break;
		case KEY_VOLUMEUP: n = 1; break;
		case KEY_VOLUMEDOWN: n = 2; break;
		default: return;
		}
	} else return;
	atomic_inc(&cap_hits[n]);
	atomic_set(&cap_dot, n == 1 ? 2 : n == 2 ? 0 : 1);
}

static int cap_connect(struct input_handler *handler, struct input_dev *dev,
		       const struct input_device_id *id)
{
	struct input_handle *h;
	int ret, mask = 0;
	if (test_bit(KEY_POWER, dev->keybit)) mask |= 1;
	if (test_bit(KEY_VOLUMEUP, dev->keybit)) mask |= 2;
	if (test_bit(KEY_VOLUMEDOWN, dev->keybit)) mask |= 4;
	if (test_bit(ABS_MT_POSITION_X, dev->absbit)) mask |= 8;
	if (!mask) return -ENODEV;
	h = kzalloc(sizeof(*h), GFP_KERNEL);
	if (!h) return -ENOMEM;
	h->dev = dev;
	h->handler = handler;
	h->name = "capsule";
	ret = input_register_handle(h);
	if (ret) goto fail;
	ret = input_open_device(h);
	if (ret) {
		input_unregister_handle(h);
		goto fail;
	}
	atomic_or(mask, &cap_types);
	atomic_inc(&cap_attached);
	return 0;
fail:
	kfree(h);
	return ret;
}

static void cap_disconnect(struct input_handle *h)
{
	input_close_device(h);
	input_unregister_handle(h);
	atomic_dec(&cap_attached);
	kfree(h);
}

static const struct input_device_id cap_ids[] = {
	{ .flags = INPUT_DEVICE_ID_MATCH_EVBIT, .evbit = { BIT_MASK(EV_KEY) } },
	{ .flags = INPUT_DEVICE_ID_MATCH_EVBIT, .evbit = { BIT_MASK(EV_ABS) } },
	{ }
};
static struct input_handler cap_input = {
	.event = cap_event, .connect = cap_connect, .disconnect = cap_disconnect,
	.name = "capsule", .id_table = cap_ids,
};
