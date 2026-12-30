// SPDX-License-Identifier: GPL-2.0
/*
 * AXS15260 / AXS TDDI Capacitive Touchscreen Driver for MTK TPD Framework
 * Protocol: 2-byte header + 5 x 6-byte touch point records (I2C 0x3b)
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/interrupt.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/regulator/consumer.h>

#include "tpd.h"

/* tpd_gpio_output()/tpd_gpio_as_int() pin indices (mtk_tpd.c) */
#ifndef GTP_RST_PORT
#define GTP_RST_PORT		0
#endif
#ifndef GTP_INT_PORT
#define GTP_INT_PORT		1
#endif

#define AXS_RESUME_RESET_DELAY	20	/* ms, stock value */

#define AXS_DRIVER_NAME		"axs_ts"
#define AXS_MAX_POINTS		5
#define AXS_ONE_EVENT_LEN	6
#define AXS_HEADER_LEN		2
#define AXS_POINT_BUF_SIZE	(AXS_HEADER_LEN + AXS_MAX_POINTS * AXS_ONE_EVENT_LEN)

#define AXS_TOUCH_DOWN		0
#define AXS_TOUCH_UP		1
#define AXS_TOUCH_CONTACT	2

#define AXS_MAX_X		480
#define AXS_MAX_Y		960

struct axs_ts_data {
	struct i2c_client *client;
	struct input_dev *input_dev;
	struct mutex bus_lock;
	unsigned int irq;
	bool suspended;
	u8 point_buf[AXS_POINT_BUF_SIZE];
	u32 active_mask;
};

static struct axs_ts_data *g_axs_data;

static int axs_i2c_read(struct i2c_client *client, u8 *buf, u16 len)
{
	struct i2c_msg msg = {
		.addr = client->addr,
		.flags = I2C_M_RD,
		.len = len,
		.buf = buf,
	};
	int ret;

	ret = i2c_transfer(client->adapter, &msg, 1);
	if (ret < 0) {
		dev_err(&client->dev, "axs i2c read failed: %d\n", ret);
		return ret;
	}
	return 0;
}

static void axs_reset_proc(int delay_ms)
{
	tpd_gpio_output(GTP_RST_PORT, 1);
	msleep(1);
	tpd_gpio_output(GTP_RST_PORT, 0);
	msleep(10);
	tpd_gpio_output(GTP_RST_PORT, 1);
	if (delay_ms > 0)
		msleep(delay_ms);
}

static void axs_release_all_finger(struct axs_ts_data *ts)
{
	int i;

	if (!ts || !ts->input_dev)
		return;

	for (i = 0; i < AXS_MAX_POINTS; i++) {
		input_mt_slot(ts->input_dev, i);
		input_mt_report_slot_state(ts->input_dev, MT_TOOL_FINGER, false);
	}
	input_report_key(ts->input_dev, BTN_TOUCH, 0);
	input_sync(ts->input_dev);
	ts->active_mask = 0;
}

static irqreturn_t axs_ts_interrupt(int irq, void *dev_id)
{
	struct axs_ts_data *ts = dev_id;
	u8 *buf;
	u8 point_num;
	u32 current_mask = 0;
	int i, ret, touch_count = 0;

	if (!ts || ts->suspended)
		return IRQ_HANDLED;

	buf = ts->point_buf;
	mutex_lock(&ts->bus_lock);
	memset(buf, 0xFF, AXS_POINT_BUF_SIZE);
	ret = axs_i2c_read(ts->client, buf, AXS_POINT_BUF_SIZE);
	mutex_unlock(&ts->bus_lock);

	if (ret < 0)
		return IRQ_HANDLED;

	/* Header byte 0 must be 0 for standard touch packets */
	if (buf[0] != 0)
		return IRQ_HANDLED;

	if (buf[1] & 0xF0)
		return IRQ_HANDLED;

	point_num = buf[1] & 0x0F;
	if (point_num > AXS_MAX_POINTS)
		point_num = AXS_MAX_POINTS;

	for (i = 0; i < point_num; i++) {
		const u8 *p = &buf[AXS_HEADER_LEN + i * AXS_ONE_EVENT_LEN];
		u8 id_hi = p[2];
		u8 id, type;
		u16 x, y;
		u8 weight, area;

		if (id_hi >= 0x50)
			break;

		x = ((p[0] & 0x0F) << 8) | p[1];
		y = ((p[2] & 0x0F) << 8) | p[3];
		type = p[0] >> 6;
		id = p[2] >> 4;
		weight = p[4];
		area = p[5] >> 4;

		if (id >= AXS_MAX_POINTS)
			continue;

		input_mt_slot(ts->input_dev, id);
		if (type == AXS_TOUCH_DOWN || type == AXS_TOUCH_CONTACT) {
			input_mt_report_slot_state(ts->input_dev,
						   MT_TOOL_FINGER, true);
			input_report_abs(ts->input_dev, ABS_MT_PRESSURE,
					 weight > 0 ? weight : 0x3F);
			input_report_abs(ts->input_dev, ABS_MT_TOUCH_MAJOR,
					 area >= 1 ? area : 9);
			input_report_abs(ts->input_dev, ABS_MT_POSITION_X, x);
			input_report_abs(ts->input_dev, ABS_MT_POSITION_Y, y);
			current_mask |= BIT(id);
			touch_count++;
		} else {
			input_mt_report_slot_state(ts->input_dev,
						   MT_TOOL_FINGER, false);
		}
	}

	/* Release slots that disappeared without an explicit UP record */
	for (i = 0; i < AXS_MAX_POINTS; i++) {
		if ((ts->active_mask & BIT(i)) && !(current_mask & BIT(i))) {
			input_mt_slot(ts->input_dev, i);
			input_mt_report_slot_state(ts->input_dev,
						   MT_TOOL_FINGER, false);
		}
	}

	ts->active_mask = current_mask;
	input_report_key(ts->input_dev, BTN_TOUCH, touch_count > 0 ? 1 : 0);
	input_sync(ts->input_dev);

	return IRQ_HANDLED;
}

static int axs_ts_probe(struct i2c_client *client,
			const struct i2c_device_id *id)
{
	struct axs_ts_data *ts;
	struct device_node *node;
	int ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -ENODEV;

	ts = devm_kzalloc(&client->dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->client = client;
	mutex_init(&ts->bus_lock);
	i2c_set_clientdata(client, ts);
	g_axs_data = ts;

	tpd_gpio_as_int(GTP_INT_PORT);
	axs_reset_proc(50);

	ts->input_dev = devm_input_allocate_device(&client->dev);
	if (!ts->input_dev)
		return -ENOMEM;

	ts->input_dev->name = AXS_DRIVER_NAME;
	ts->input_dev->id.bustype = BUS_I2C;
	ts->input_dev->dev.parent = &client->dev;

	__set_bit(EV_ABS, ts->input_dev->evbit);
	__set_bit(EV_KEY, ts->input_dev->evbit);
	__set_bit(BTN_TOUCH, ts->input_dev->keybit);
	__set_bit(INPUT_PROP_DIRECT, ts->input_dev->propbit);

	input_mt_init_slots(ts->input_dev, AXS_MAX_POINTS, INPUT_MT_DIRECT);
	input_set_abs_params(ts->input_dev, ABS_MT_POSITION_X,
			     0, AXS_MAX_X - 1, 0, 0);
	input_set_abs_params(ts->input_dev, ABS_MT_POSITION_Y,
			     0, AXS_MAX_Y - 1, 0, 0);
	input_set_abs_params(ts->input_dev, ABS_MT_PRESSURE, 0, 255, 0, 0);
	input_set_abs_params(ts->input_dev, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);

	ret = input_register_device(ts->input_dev);
	if (ret)
		return ret;

	/*
	 * The touch EINT lives on the "mediatek,touch" node (dtbo
	 * fragment@42: interrupts = <0 2 0 0>); the cap_touch I2C node
	 * carries no interrupts property.
	 */
	node = of_find_compatible_node(NULL, NULL, "mediatek,touch");
	if (node) {
		ts->irq = irq_of_parse_and_map(node, 0);
		of_node_put(node);
	}
	if (!ts->irq) {
		node = of_find_compatible_node(NULL, NULL,
					       "mediatek,cap_touch");
		if (node) {
			ts->irq = irq_of_parse_and_map(node, 0);
			of_node_put(node);
		}
	}
	if (!ts->irq)
		ts->irq = client->irq;
	if (!ts->irq) {
		dev_err(&client->dev, "no touch irq found\n");
		return -EINVAL;
	}

	ret = devm_request_threaded_irq(&client->dev, ts->irq, NULL,
					axs_ts_interrupt,
					IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
					AXS_DRIVER_NAME, ts);
	if (ret) {
		dev_err(&client->dev, "failed to request irq %u: %d\n",
			ts->irq, ret);
		return ret;
	}

	tpd_load_status = 1;
	dev_info(&client->dev, "axs_ts probed successfully (irq=%u)\n",
		 ts->irq);
	return 0;
}

static int axs_ts_remove(struct i2c_client *client)
{
	g_axs_data = NULL;
	return 0;
}

static const struct of_device_id axs_dt_match[] = {
	{ .compatible = "mediatek,cap_touch" },
	{ }
};
MODULE_DEVICE_TABLE(of, axs_dt_match);

static const struct i2c_device_id axs_ts_id[] = {
	{ AXS_DRIVER_NAME, 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, axs_ts_id);

static struct i2c_driver axs_ts_driver = {
	.probe = axs_ts_probe,
	.remove = axs_ts_remove,
	.id_table = axs_ts_id,
	.driver = {
		.name = AXS_DRIVER_NAME,
		.of_match_table = axs_dt_match,
	},
};

static int axs_tpd_local_init(void)
{
	int ret;

	tpd->reg = regulator_get(tpd->tpd_dev, "vtouch");
	if (!IS_ERR_OR_NULL(tpd->reg)) {
		ret = regulator_set_voltage(tpd->reg, 2800000, 2800000);
		if (ret)
			pr_err("[AXS] vtouch set 2.8V failed: %d\n", ret);
		ret = regulator_enable(tpd->reg);
		if (ret)
			pr_err("[AXS] vtouch enable failed: %d\n", ret);
	}

	ret = i2c_add_driver(&axs_ts_driver);
	if (ret) {
		pr_err("[AXS] i2c_add_driver failed: %d\n", ret);
		return ret;
	}

	if (tpd_load_status == 0) {
		pr_err("[AXS] touch panel not probed\n");
		i2c_del_driver(&axs_ts_driver);
		return -1;
	}

	return 0;
}

static void axs_tpd_suspend(struct device *h)
{
	if (!g_axs_data || g_axs_data->suspended)
		return;

	g_axs_data->suspended = true;
	disable_irq(g_axs_data->irq);
	axs_release_all_finger(g_axs_data);
}

static void axs_tpd_resume(struct device *h)
{
	if (!g_axs_data || !g_axs_data->suspended)
		return;

	axs_release_all_finger(g_axs_data);
	axs_reset_proc(AXS_RESUME_RESET_DELAY);
	g_axs_data->suspended = false;
	enable_irq(g_axs_data->irq);
}

static struct tpd_driver_t axs_tpd_device_driver = {
	.tpd_device_name = AXS_DRIVER_NAME,
	.tpd_local_init = axs_tpd_local_init,
	.suspend = axs_tpd_suspend,
	.resume = axs_tpd_resume,
};

static int __init axs_tpd_driver_init(void)
{
	tpd_get_dts_info();
	if (tpd_driver_add(&axs_tpd_device_driver) < 0)
		pr_err("[AXS] add tpd driver failed\n");
	return 0;
}

static void __exit axs_tpd_driver_exit(void)
{
	tpd_driver_remove(&axs_tpd_device_driver);
}

module_init(axs_tpd_driver_init);
module_exit(axs_tpd_driver_exit);
MODULE_LICENSE("GPL v2");
