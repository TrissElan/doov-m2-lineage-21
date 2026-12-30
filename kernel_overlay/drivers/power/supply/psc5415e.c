// SPDX-License-Identifier: GPL-2.0
/*
 * Prisemi PSC5415E switching charger driver for the MediaTek
 * charger_class / mtk_charger stack (drivers/power/supply).
 *
 * Behaviour (vendor-code probing, init register sequence, CV/ICHG/AICR
 * mapping, charge-enable pinctrl handling and OTG watchdog kicking)
 * matches the stock DOOV M2 (MT6762) kernel.
 */

#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <linux/notifier.h>
#include <linux/pm_wakeup.h>
#include <linux/platform_device.h>
#include <linux/i2c.h>
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/workqueue.h>
#include <linux/pinctrl/consumer.h>
#include <linux/power_supply.h>
#include <linux/of.h>
#include <linux/of_device.h>

#include "psc5415e.h"
#include "charger_class.h"
#include "mtk_charger.h"

/* CON4 I_CHR[2:0] */
static const unsigned int PSC5415E_CSTH[] = {
	800000, 1000000, 1200000, 1400000,
	1600000, 1800000, 2000000, 2300000
};

/* CON1 LIN_LIMIT[1:0] */
static const unsigned int PSC5415E_INPUT_CSTH[] = {
	100000, 500000, 800000, 3000000
};

#define PSC5415E_IO_LEVEL_THRESHOLD	350000
#define PSC5415E_AICR_NO_LIMIT_TH	500000
#define PSC5415E_ITERM_DEFAULT		6
#define PSC5415E_VENDER_RETRY		5
#define PSC5415E_OTG_KICK_INTERVAL	20	/* seconds */

struct psc5415e_info {
	struct charger_device *chg_dev;
	struct charger_properties chg_props;
	struct device *dev;
	struct hrtimer otg_kick_timer;
	struct workqueue_struct *otg_boost_workq;
	struct work_struct kick_work;
	unsigned int polling_interval;
	bool polling_enabled;

	const char *chg_dev_name;

	struct pinctrl *pinctrl;
	struct pinctrl_state *pins_default;
	struct pinctrl_state *chg_en_low;
	struct pinctrl_state *chg_en_high;
};

static struct psc5415e_info *g_info;
static struct i2c_client *new_client;
static const struct i2c_device_id psc5415e_i2c_id[] = {
	{ "psc5415e", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, psc5415e_i2c_id);

static unsigned char psc5415e_reg[PSC5415E_REG_NUM];
static DEFINE_MUTEX(psc5415e_i2c_access);
static DEFINE_MUTEX(psc5415e_access_lock);

static void enable_boost_polling(bool poll_en);

/* ------------------------------------------------------------------ */
/* Table helpers                                                      */
/* ------------------------------------------------------------------ */

static unsigned int psc5415e_value_to_parameter(const unsigned int *parameter,
						const unsigned int array_size,
						const unsigned int val)
{
	if (val < array_size)
		return parameter[val];
	pr_info("Can't find the parameter\n");
	return parameter[0];
}

static unsigned int psc5415e_parameter_to_value(const unsigned int *parameter,
						const unsigned int array_size,
						const unsigned int val)
{
	unsigned int i;

	for (i = 0; i < array_size; i++) {
		if (val == parameter[i])
			return i;
	}

	pr_info("NO register value match\n");
	return 0;
}

static unsigned int psc5415e_find_closest_level(const unsigned int *pList,
						unsigned int number,
						unsigned int level)
{
	unsigned int i;

	if (pList[0] < pList[1]) {
		for (i = number - 1; i != 0; i--) {
			if (pList[i] <= level)
				return pList[i];
		}
		pr_info("Can't find closest level\n");
		return pList[0];
	}

	for (i = 0; i < number; i++) {
		if (pList[i] <= level)
			return pList[i];
	}
	pr_info("Can't find closest level\n");
	return pList[number - 1];
}

/* ------------------------------------------------------------------ */
/* I2C access                                                         */
/* ------------------------------------------------------------------ */

static int psc5415e_read_byte(u8 reg_addr, u8 *rd_buf)
{
	struct i2c_msg msg[2];
	u8 w_buf = reg_addr;
	int ret;

	if (!new_client)
		return -ENODEV;

	msg[0].addr = new_client->addr;
	msg[0].flags = 0;
	msg[0].len = 1;
	msg[0].buf = &w_buf;

	msg[1].addr = new_client->addr;
	msg[1].flags = I2C_M_RD;
	msg[1].len = 1;
	msg[1].buf = rd_buf;

	mutex_lock(&psc5415e_i2c_access);
	ret = i2c_transfer(new_client->adapter, msg, 2);
	mutex_unlock(&psc5415e_i2c_access);

	return ret == 2 ? 0 : (ret < 0 ? ret : -EIO);
}

static int psc5415e_write_byte(u8 reg_addr, u8 data)
{
	struct i2c_msg msg;
	u8 w_buf[2] = { reg_addr, data };
	int ret;

	if (!new_client)
		return -ENODEV;

	msg.addr = new_client->addr;
	msg.flags = 0;
	msg.len = 2;
	msg.buf = w_buf;

	mutex_lock(&psc5415e_i2c_access);
	ret = i2c_transfer(new_client->adapter, &msg, 1);
	mutex_unlock(&psc5415e_i2c_access);

	return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
}

int psc5415e_read_interface(unsigned char reg_num, unsigned char *val,
			    unsigned char mask, unsigned char shift)
{
	u8 reg = 0;
	int ret;

	ret = psc5415e_read_byte(reg_num, &reg);
	pr_debug_ratelimited("psc5415e Reg[%x] = 0x%x\n", reg_num, reg);
	reg &= (mask << shift);
	*val = (reg >> shift);

	return ret;
}

int psc5415e_config_interface(unsigned char reg_num, unsigned char val,
			      unsigned char mask, unsigned char shift)
{
	u8 reg = 0;
	u8 reg_ori;
	int ret;

	mutex_lock(&psc5415e_access_lock);
	ret = psc5415e_read_byte(reg_num, &reg);
	if (ret < 0) {
		mutex_unlock(&psc5415e_access_lock);
		return ret;
	}
	reg_ori = reg;
	reg &= ~(mask << shift);
	reg |= (val << shift);
	/* CON4 bit7 (RESET) reads back as 1 after reset; never latch it. */
	if (reg_num == PSC5415E_CON4 &&
	    !(mask == PSC_CON4_RESET_MASK && shift == PSC_CON4_RESET_SHIFT))
		reg &= ~(1 << PSC_CON4_RESET_SHIFT);

	ret = psc5415e_write_byte(reg_num, reg);
	mutex_unlock(&psc5415e_access_lock);
	pr_debug_ratelimited("psc5415e write Reg[%x]=0x%x from 0x%x\n",
			     reg_num, reg, reg_ori);

	return ret;
}

int psc5415e_reg_config_interface(unsigned char reg_num, unsigned char val)
{
	return psc5415e_write_byte(reg_num, val);
}

/* ------------------------------------------------------------------ */
/* Register field accessors                                           */
/* ------------------------------------------------------------------ */

static void psc5415e_set_tmr_rst(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON0, val,
				  PSC_CON0_TMR_RST_MASK,
				  PSC_CON0_TMR_RST_SHIFT);
}

static unsigned int psc5415e_get_chip_status(void)
{
	unsigned char val = 0;

	psc5415e_read_interface(PSC5415E_CON0, &val,
				PSC_CON0_STAT_MASK, PSC_CON0_STAT_SHIFT);
	return val;
}

unsigned int psc5415e_get_charging_status(void)
{
	return psc5415e_get_chip_status();
}
EXPORT_SYMBOL(psc5415e_get_charging_status);

static void psc5415e_set_input_charging_current(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON1, val,
				  PSC_CON1_LIN_LIMIT_MASK,
				  PSC_CON1_LIN_LIMIT_SHIFT);
}

static unsigned int psc5415e_get_input_charging_current(void)
{
	unsigned char val = 0;

	psc5415e_read_interface(PSC5415E_CON1, &val,
				PSC_CON1_LIN_LIMIT_MASK,
				PSC_CON1_LIN_LIMIT_SHIFT);
	return val;
}

static void psc5415e_set_te(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON1, val,
				  PSC_CON1_TE_MASK, PSC_CON1_TE_SHIFT);
}

static void psc5415e_set_ce(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON1, val,
				  PSC_CON1_CE_MASK, PSC_CON1_CE_SHIFT);
}

static void psc5415e_set_opa_mode(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON1, val,
				  PSC_CON1_OPA_MODE_MASK,
				  PSC_CON1_OPA_MODE_SHIFT);
}

static void psc5415e_set_oreg(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON2, val,
				  PSC_CON2_OREG_MASK, PSC_CON2_OREG_SHIFT);
}

static unsigned int psc5415e_get_vender_code(void)
{
	unsigned char val = 0;

	psc5415e_read_interface(PSC5415E_CON3, &val,
				PSC_CON3_VENDER_CODE_MASK,
				PSC_CON3_VENDER_CODE_SHIFT);
	return val;
}

static void psc5415e_set_reset(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON4, val,
				  PSC_CON4_RESET_MASK, PSC_CON4_RESET_SHIFT);
}

static void psc5415e_set_iocharge(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON4, val,
				  PSC_CON4_I_CHR_MASK, PSC_CON4_I_CHR_SHIFT);
}

static unsigned int psc5415e_get_iocharge(void)
{
	unsigned char val = 0;

	psc5415e_read_interface(PSC5415E_CON4, &val,
				PSC_CON4_I_CHR_MASK, PSC_CON4_I_CHR_SHIFT);
	return val;
}

static void psc5415e_set_iterm(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON4, val,
				  PSC_CON4_I_TERM_MASK, PSC_CON4_I_TERM_SHIFT);
}

void psc5415e_set_add20mV_vreg(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON5, val,
				  PSC_CON5_ADD20MV_MASK,
				  PSC_CON5_ADD20MV_SHIFT);
}

void psc5415e_set_dis_vreg(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON5, val,
				  PSC_CON5_DIS_VREG_MASK,
				  PSC_CON5_DIS_VREG_SHIFT);
}

void psc5415e_set_io_level(unsigned int val)
{
	psc5415e_config_interface(PSC5415E_CON5, val,
				  PSC_CON5_IO_LEVEL_MASK,
				  PSC_CON5_IO_LEVEL_SHIFT);
}

static void psc5415e_select_pins(struct pinctrl_state *state)
{
	if (g_info && !IS_ERR_OR_NULL(g_info->pinctrl) &&
	    !IS_ERR_OR_NULL(state))
		pinctrl_select_state(g_info->pinctrl, state);
}

/* ------------------------------------------------------------------ */
/* charger_ops                                                        */
/* ------------------------------------------------------------------ */

static int psc5415e_dump_register(struct charger_device *chg_dev)
{
	int i;

	for (i = 0; i < PSC5415E_REG_NUM; i++) {
		if (psc5415e_read_byte(i, &psc5415e_reg[i]) < 0)
			return -EIO;
		pr_debug("psc5415e cz [0x%x]=0x%x ", i, psc5415e_reg[i]);
	}
	pr_debug("\n");

	return 0;
}

static int psc5415e_do_event(struct charger_device *chg_dev, u32 event,
			     u32 args)
{
	if (!chg_dev)
		return -EINVAL;

	pr_info("%s: event = %u\n", __func__, event);

	switch (event) {
	case EVENT_FULL:
		charger_dev_notify(chg_dev, CHARGER_DEV_NOTIFY_EOC);
		break;
	case EVENT_RECHARGE:
		charger_dev_notify(chg_dev, CHARGER_DEV_NOTIFY_RECHG);
		break;
	default:
		break;
	}

	return 0;
}

static int psc5415e_enable_charging(struct charger_device *chg_dev, bool en)
{
	if (en) {
		psc5415e_set_ce(0);
		psc5415e_select_pins(g_info ? g_info->chg_en_low : NULL);
		pr_info("psc5415e calm enable charging\n");
	} else {
		psc5415e_set_ce(1);
		psc5415e_select_pins(g_info ? g_info->chg_en_high : NULL);
		pr_info("psc5415e calm disable charging\n");
	}

	return 0;
}

static int psc5415e_set_cv_voltage(struct charger_device *chg_dev, u32 cv)
{
	unsigned int set_cv_voltage;
	unsigned int register_value;

	if (cv < 4200000) {
		register_value = PSC5415E_OREG_4100MV;
		set_cv_voltage = 4100000;
	} else if (cv < 4350000) {
		register_value = PSC5415E_OREG_4200MV;
		set_cv_voltage = 4200000;
	} else if (cv < 4400000) {
		register_value = PSC5415E_OREG_4350MV;
		set_cv_voltage = 4350000;
	} else {
		register_value = PSC5415E_OREG_4400MV;
		set_cv_voltage = 4400000;
	}

	pr_info("charging_set_cv_voltage register_value=0x%x %u %u\n",
		register_value, cv, set_cv_voltage);
	psc5415e_set_oreg(register_value);

	return 0;
}

static int psc5415e_get_current(struct charger_device *chg_dev, u32 *ichg)
{
	/*
	 * The stock binary reads CON1[7:6] here (copy of an hl7005 bug);
	 * report the real fast-charge current field CON4[6:4] instead.
	 */
	*ichg = psc5415e_value_to_parameter(PSC5415E_CSTH,
					    ARRAY_SIZE(PSC5415E_CSTH),
					    psc5415e_get_iocharge());
	return 0;
}

static int psc5415e_set_current(struct charger_device *chg_dev,
				u32 current_value)
{
	unsigned int set_chr_current;
	unsigned int register_value;

	if (current_value <= PSC5415E_IO_LEVEL_THRESHOLD) {
		psc5415e_set_io_level(1);
	} else {
		psc5415e_set_io_level(0);
		set_chr_current = psc5415e_find_closest_level(PSC5415E_CSTH,
					ARRAY_SIZE(PSC5415E_CSTH),
					current_value);
		register_value = psc5415e_parameter_to_value(PSC5415E_CSTH,
					ARRAY_SIZE(PSC5415E_CSTH),
					set_chr_current);
		psc5415e_set_iocharge(register_value);
	}

	psc5415e_set_iterm(PSC5415E_ITERM_DEFAULT);
	psc5415e_set_te(1);

	return 0;
}

static int psc5415e_get_input_current(struct charger_device *chg_dev,
				      u32 *aicr)
{
	*aicr = psc5415e_value_to_parameter(PSC5415E_INPUT_CSTH,
					    ARRAY_SIZE(PSC5415E_INPUT_CSTH),
					    psc5415e_get_input_charging_current());
	return 0;
}

static int psc5415e_set_input_current(struct charger_device *chg_dev,
				      u32 current_value)
{
	unsigned int set_chr_current;
	unsigned int register_value;

	if (current_value > PSC5415E_AICR_NO_LIMIT_TH) {
		register_value = 0x3;
	} else {
		set_chr_current = psc5415e_find_closest_level(
					PSC5415E_INPUT_CSTH,
					ARRAY_SIZE(PSC5415E_INPUT_CSTH),
					current_value);
		register_value = psc5415e_parameter_to_value(
					PSC5415E_INPUT_CSTH,
					ARRAY_SIZE(PSC5415E_INPUT_CSTH),
					set_chr_current);
		/* Never drop below the 500mA step */
		if (register_value == 0)
			register_value = 1;
	}

	psc5415e_set_input_charging_current(register_value);

	return 0;
}

static int psc5415e_get_charging_done(struct charger_device *chg_dev,
				      bool *is_done)
{
	*is_done = (psc5415e_get_chip_status() == PSC_STAT_DONE);
	return 0;
}

static int psc5415e_reset_watch_dog_timer(struct charger_device *chg_dev)
{
	psc5415e_set_tmr_rst(1);
	return 0;
}

static int psc5415e_charger_enable_otg(struct charger_device *chg_dev, bool en)
{
	psc5415e_set_opa_mode(en ? 1 : 0);
	enable_boost_polling(en);
	return 0;
}

/* ------------------------------------------------------------------ */
/* OTG boost watchdog kick                                            */
/* ------------------------------------------------------------------ */

static void enable_boost_polling(bool poll_en)
{
	if (!g_info)
		return;

	if (poll_en) {
		hrtimer_start(&g_info->otg_kick_timer,
			      ktime_set(g_info->polling_interval, 0),
			      HRTIMER_MODE_REL);
		g_info->polling_enabled = true;
	} else {
		g_info->polling_enabled = false;
		hrtimer_cancel(&g_info->otg_kick_timer);
	}
}

static void usbotg_boost_kick_work(struct work_struct *work)
{
	struct psc5415e_info *info =
		container_of(work, struct psc5415e_info, kick_work);

	pr_debug_ratelimited("psc5415e otg detect\n");

	psc5415e_set_tmr_rst(1);

	if (info->polling_enabled)
		hrtimer_start(&info->otg_kick_timer,
			      ktime_set(info->polling_interval, 0),
			      HRTIMER_MODE_REL);
}

static enum hrtimer_restart usbotg_hrtimer_func(struct hrtimer *timer)
{
	struct psc5415e_info *info =
		container_of(timer, struct psc5415e_info, otg_kick_timer);

	queue_work(info->otg_boost_workq, &info->kick_work);

	return HRTIMER_NORESTART;
}

static const struct charger_ops psc5415e_chg_ops = {
	/* Normal charging */
	.dump_registers = psc5415e_dump_register,
	.enable = psc5415e_enable_charging,
	.get_charging_current = psc5415e_get_current,
	.set_charging_current = psc5415e_set_current,
	.get_input_current = psc5415e_get_input_current,
	.set_input_current = psc5415e_set_input_current,
	.set_constant_voltage = psc5415e_set_cv_voltage,
	.kick_wdt = psc5415e_reset_watch_dog_timer,
	.is_charging_done = psc5415e_get_charging_done,
	/* OTG */
	.enable_otg = psc5415e_charger_enable_otg,
	.event = psc5415e_do_event,
};

/* ------------------------------------------------------------------ */
/* Probe                                                              */
/* ------------------------------------------------------------------ */

static int psc5415e_parse_dt(struct psc5415e_info *info, struct device *dev)
{
	struct device_node *np = dev->of_node;

	pr_info("%s\n", __func__);

	if (!np) {
		pr_err("%s: no of node\n", __func__);
		return -ENODEV;
	}

	if (of_property_read_string(np, "charger_name",
				    &info->chg_dev_name) < 0) {
		info->chg_dev_name = "primary_chg";
		pr_warn("%s: no charger name\n", __func__);
	}

	if (of_property_read_string(np, "alias_name",
				    &info->chg_props.alias_name) < 0) {
		info->chg_props.alias_name = "psc5415e";
		pr_warn("%s: no alias name\n", __func__);
	}

	return 0;
}

static int psc5415e_pinctrl_init(struct psc5415e_info *info,
				 struct device *dev)
{
	info->pinctrl = devm_pinctrl_get(dev);
	if (IS_ERR(info->pinctrl)) {
		dev_err(dev, "Cannot find psc5415e pinctrl!\n");
		return PTR_ERR(info->pinctrl);
	}

	info->pins_default = pinctrl_lookup_state(info->pinctrl, "default");
	if (IS_ERR(info->pins_default))
		dev_err(dev, "Cannot find pinctrl default %ld!\n",
			PTR_ERR(info->pins_default));

	info->chg_en_high = pinctrl_lookup_state(info->pinctrl,
						 "psc_chg_en_high");
	if (IS_ERR(info->chg_en_high)) {
		dev_err(dev, "Cannot find pinctrl psc_chg_en_high!\n");
		return PTR_ERR(info->chg_en_high);
	}

	info->chg_en_low = pinctrl_lookup_state(info->pinctrl,
						"psc_chg_en_low");
	if (IS_ERR(info->chg_en_low)) {
		dev_err(dev, "Cannot find pinctrl psc_chg_en_low!\n");
		return PTR_ERR(info->chg_en_low);
	}

	return 0;
}

static void psc5415e_hw_init(void)
{
	/* ISAFE / VSAFE */
	psc5415e_reg_config_interface(PSC5415E_CON6, 0x70);
	/* kick chip watchdog */
	psc5415e_reg_config_interface(PSC5415E_CON0, 0xc0);
	/* vendor specific */
	psc5415e_reg_config_interface(PSC5415E_REG51, 0x01);
	/* LIN_LIMIT=no limit, TE=1, CE=0, HZ_MODE=0, OPA_MODE=0 */
	psc5415e_reg_config_interface(PSC5415E_CON1, 0xb8);
	psc5415e_reg_config_interface(PSC5415E_CON5, 0x01);
	/* I_CHR=1, I_TERM=2 */
	psc5415e_reg_config_interface(PSC5415E_CON4, 0x1a);

	pr_info("%s psc5415e_hw_init\n", __func__);
}

static int psc5415e_driver_probe(struct i2c_client *client,
				 const struct i2c_device_id *id)
{
	struct psc5415e_info *info;
	unsigned int vender_code = 0;
	int cnt;
	int ret;

	info = devm_kzalloc(&client->dev, sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;

	new_client = client;
	info->dev = &client->dev;

	ret = psc5415e_parse_dt(info, &client->dev);
	if (ret < 0)
		goto err_out;

	ret = psc5415e_pinctrl_init(info, &client->dev);
	if (ret < 0)
		goto err_out;

	for (cnt = 0; cnt < PSC5415E_VENDER_RETRY; cnt++) {
		vender_code = psc5415e_get_vender_code();
		if (vender_code == PSC5415E_VENDER_CODE)
			break;
		pr_err("psc5415e_get_vender_code failed,cnt = %d\n", cnt);
		if (vender_code == PSC5415E_HL7005_CODE)
			break;
	}

	if (vender_code != PSC5415E_VENDER_CODE) {
		pr_err("%s: psc5415e is not exist\n", __func__);
		ret = -ENODEV;
		goto err_out;
	}

	info->chg_dev = charger_device_register(info->chg_dev_name,
						&client->dev, info,
						&psc5415e_chg_ops,
						&info->chg_props);
	if (IS_ERR_OR_NULL(info->chg_dev)) {
		pr_err("%s: register charger device failed\n", __func__);
		ret = info->chg_dev ? PTR_ERR(info->chg_dev) : -ENODEV;
		goto err_out;
	}

	psc5415e_hw_init();
	psc5415e_dump_register(info->chg_dev);

	hrtimer_init(&info->otg_kick_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	info->otg_kick_timer.function = usbotg_hrtimer_func;

	info->otg_boost_workq =
		create_singlethread_workqueue("otg_boost_workq");
	if (!info->otg_boost_workq) {
		charger_device_unregister(info->chg_dev);
		ret = -ENOMEM;
		goto err_out;
	}
	INIT_WORK(&info->kick_work, usbotg_boost_kick_work);
	info->polling_interval = PSC5415E_OTG_KICK_INTERVAL;

	i2c_set_clientdata(client, info);
	g_info = info;

	return 0;

err_out:
	new_client = NULL;
	return ret;
}

static int psc5415e_driver_remove(struct i2c_client *client)
{
	struct psc5415e_info *info = i2c_get_clientdata(client);

	psc5415e_set_reset(1);

	if (info) {
		info->polling_enabled = false;
		hrtimer_cancel(&info->otg_kick_timer);
		if (info->otg_boost_workq) {
			cancel_work_sync(&info->kick_work);
			destroy_workqueue(info->otg_boost_workq);
		}
		charger_device_unregister(info->chg_dev);
	}
	g_info = NULL;

	return 0;
}

static void psc5415e_driver_shutdown(struct i2c_client *client)
{
	psc5415e_set_reset(1);
	pr_info("%s: psc5415e reset\n", __func__);
}

static const struct of_device_id psc5415e_of_match[] = {
	{ .compatible = "prisemi,psc5415e" },
	{ },
};
MODULE_DEVICE_TABLE(of, psc5415e_of_match);

static struct i2c_driver psc5415e_driver = {
	.driver = {
		.name = "psc5415e",
		.owner = THIS_MODULE,
		.of_match_table = psc5415e_of_match,
	},
	.probe = psc5415e_driver_probe,
	.remove = psc5415e_driver_remove,
	.shutdown = psc5415e_driver_shutdown,
	.id_table = psc5415e_i2c_id,
};

static int __init psc5415e_init(void)
{
	if (i2c_add_driver(&psc5415e_driver) != 0)
		pr_info("Failed to register psc5415e i2c driver.\n");
	else
		pr_info("Success to register psc5415e i2c driver.\n");

	return 0;
}

static void __exit psc5415e_exit(void)
{
	i2c_del_driver(&psc5415e_driver);
}

module_init(psc5415e_init);
module_exit(psc5415e_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("I2C PSC5415E Charger Driver");
