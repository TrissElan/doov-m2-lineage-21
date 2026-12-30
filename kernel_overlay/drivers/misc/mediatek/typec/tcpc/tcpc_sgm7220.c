// SPDX-License-Identifier: GPL-2.0
/*
 * SGMICRO SGM7220 USB Type-C CC logic / port controller driver
 * for the MediaTek TCPC class framework.
 *
 * The SGM7220 is not a TCPCI compliant part: it performs CC detection
 * autonomously and reports the result through a small register file.
 * This driver adapts that model to the tcpc_ops interface and drives
 * the type-c attach/detach notifications directly from the IRQ worker.
 */

#include <linux/init.h>
#include <linux/module.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/i2c.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/gpio.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/semaphore.h>
#include <linux/mutex.h>
#include <linux/pm_wakeup.h>
#include <linux/kthread.h>
#include <linux/cpu.h>
#include <linux/version.h>
#include <uapi/linux/sched/types.h>
#include <linux/sched/rt.h>

#include "inc/pd_dbg_info.h"
#include "inc/tcpci.h"
#include "inc/tcpm.h"
#include "inc/std_tcpci_v10.h"

#define SGM7220_DRV_VERSION	"1.0.0_MTK"

#define SGM7220_IRQ_WAKE_TIME	(500)	/* ms */

/* Register map */
#define SGM7220_REG_CSR_08		0x08
#define SGM7220_REG_CSR_09		0x09
#define SGM7220_REG_CSR_0A		0x0A
#define SGM7220_REG_CC_CTRL_45		0x45
#define SGM7220_REG_DEVICE_ID		0xA0

/* 0x08 */
#define SGM7220_CURRENT_MODE_ADV_MASK	0xC0	/* [7:6] Rp advertise */
#define SGM7220_CURRENT_MODE_ADV_HIGH	0x80	/* 3.0A */
#define SGM7220_CURRENT_MODE_DET_MASK	0x30	/* [5:4] detected Rp */
#define SGM7220_CURRENT_MODE_DET_SHIFT	4
#define SGM7220_ACCESSORY_MASK		0x0E	/* [3:1] */
#define SGM7220_ACCESSORY_SHIFT		1
#define SGM7220_ACTIVE_CABLE_MASK	0x01	/* [0] */

/* 0x09 */
#define SGM7220_ATTACHED_STATE_MASK	0xC0	/* [7:6] */
#define SGM7220_ATTACHED_STATE_SHIFT	6
#define SGM7220_CABLE_DIR_MASK		0x20	/* [5] */
#define SGM7220_CABLE_DIR_SHIFT		5
#define SGM7220_INTERRUPT_STATUS	0x10	/* [4] W1C */
#define SGM7220_DRP_DUTY_MASK		0x06	/* [2:1] */
#define SGM7220_DRP_DUTY_30		0x00
#define SGM7220_DRP_DUTY_40		0x02

/* 0x0A */
#define SGM7220_MODE_SELECT_MASK	0x30	/* [5:4] */
#define SGM7220_MODE_UFP		0x10
#define SGM7220_MODE_DFP		0x20
#define SGM7220_MODE_DRP		0x30
#define SGM7220_I2C_SOFT_RESET		0x08	/* [3] */
#define SGM7220_DISABLE_TERM		0x01	/* [0] */

/* 0x45 */
#define SGM7220_DISABLE_RD_RP		0x04	/* [2] */

/* attached state (0x09[7:6]) */
#define SGM7220_STATE_NOT_ATTACHED	0
#define SGM7220_STATE_ATTACHED_SRC	1	/* DFP: we source */
#define SGM7220_STATE_ATTACHED_SNK	2	/* UFP: we sink */
#define SGM7220_STATE_ATTACHED_ACC	3	/* accessory */

/* detected current mode (0x08[5:4]) */
#define SGM7220_CUR_MODE_DEFAULT	0
#define SGM7220_CUR_MODE_MID		1
#define SGM7220_CUR_MODE_HIGH		3

/* accessory (0x08[3:1]) */
#define SGM7220_ACC_AUDIO		4
#define SGM7220_ACC_AUDIO_CHARGED	5
#define SGM7220_ACC_DEBUG_SNK		6

/*
 * TCPC_V10_REG_ALERT_{CC,POWER}_STATUS: inc/std_tcpci_v10.h
 * TCPC_REG_POWER_STATUS_VBUS_PRES, TCPC_REG_ALERT_EXT_RA_DETACH,
 * TCPC_FLAGS_LPM_WAKEUP_WATCHDOG, TYPEC_RP_*: inc/tcpci_core.h
 */
#ifndef TYPEC_CC_VOLT_ACT_AS_SINK
#define TYPEC_CC_VOLT_ACT_AS_SINK	(1 << 2)
#endif
#ifndef TCPC_VBUS_SOURCE_0V
#define TCPC_VBUS_SOURCE_0V		(0)
#endif
#ifndef TCPC_VBUS_SOURCE_5V
#define TCPC_VBUS_SOURCE_5V		(5000)
#endif
/* Stock reports accessory changes on extended alert bit 21 (RA_DETACH) */
#define SGM7220_ALERT_EXT_ACCESSORY	TCPC_REG_ALERT_EXT_RA_DETACH

struct sgm7220_chip {
	struct i2c_client *client;
	struct device *dev;
	struct semaphore io_lock;
	struct semaphore suspend_lock;
	struct tcpc_desc *tcpc_desc;
	struct tcpc_device *tcpc;
	struct kthread_worker irq_worker;
	struct kthread_work irq_work;
	struct task_struct *irq_worker_task;
	struct wakeup_source *irq_wake_lock;
	struct mutex i2c_rw_lock;

	/* current status */
	u32 cur_mode_detect;
	u32 accessory;
	u32 active_cable;
	u32 attach_state;
	u32 cable_dir;
	/* status seen by the previous get_alert_status() */
	u32 pre_cur_mode_detect;
	u32 pre_accessory;
	u32 pre_active_cable;
	u32 pre_attach_state;
	u32 pre_cable_dir;
	/* attach state last handled by the IRQ worker */
	u32 irq_pre_attach_state;

	int irq_gpio;
	int irq;
	int chip_id;
};

static int sgm7220_probe_cnt;
static bool sgm7220_probe_done;

/* ------------------------------------------------------------------ */
/* I2C helpers                                                        */
/* ------------------------------------------------------------------ */

static int sgm7220_read_reg(struct i2c_client *client, u8 reg, u8 *val)
{
	struct sgm7220_chip *chip = i2c_get_clientdata(client);
	int ret;

	mutex_lock(&chip->i2c_rw_lock);
	ret = i2c_smbus_read_byte_data(client, reg);
	mutex_unlock(&chip->i2c_rw_lock);

	if (ret < 0) {
		dev_err(&client->dev, "%s: reg 0x%02x err %d\n",
			__func__, reg, ret);
		return ret;
	}

	*val = (u8)ret;
	return 0;
}

static int sgm7220_write_reg(struct i2c_client *client, u8 reg, u8 val)
{
	struct sgm7220_chip *chip = i2c_get_clientdata(client);
	int ret;

	mutex_lock(&chip->i2c_rw_lock);
	ret = i2c_smbus_write_byte_data(client, reg, val);
	mutex_unlock(&chip->i2c_rw_lock);

	if (ret < 0)
		dev_err(&client->dev, "%s: reg 0x%02x err %d\n",
			__func__, reg, ret);
	return ret;
}

static int sgm7220_update_reg(struct i2c_client *client, u8 reg,
			      u8 val, u8 mask)
{
	struct sgm7220_chip *chip = i2c_get_clientdata(client);
	int ret;
	u8 tmp;

	mutex_lock(&chip->i2c_rw_lock);
	ret = i2c_smbus_read_byte_data(client, reg);
	if (ret < 0) {
		mutex_unlock(&chip->i2c_rw_lock);
		dev_err(&client->dev, "%s: read 0x%02x err %d\n",
			__func__, reg, ret);
		return ret;
	}

	tmp = ((u8)ret & ~mask) | (val & mask);
	ret = i2c_smbus_write_byte_data(client, reg, tmp);
	mutex_unlock(&chip->i2c_rw_lock);

	if (ret < 0)
		dev_err(&client->dev, "%s: write 0x%02x err %d\n",
			__func__, reg, ret);
	return ret;
}

/* ------------------------------------------------------------------ */
/* Exported helpers                                                   */
/* ------------------------------------------------------------------ */

/* Force UFP (Rd only), used at probe and by the charger/OTG path. */
int sgm7220_set_sinkonly(struct tcpc_device *tcpc)
{
	struct sgm7220_chip *chip;
	int retry;
	int ret = 0;

	if (!sgm7220_probe_done || !tcpc)
		return 0;

	chip = tcpc_get_dev_data(tcpc);
	if (!chip)
		return -ENODEV;

	for (retry = 0; retry < 4; retry++) {
		ret = sgm7220_update_reg(chip->client, SGM7220_REG_CSR_0A,
					 SGM7220_DISABLE_TERM,
					 SGM7220_DISABLE_TERM);
		if (ret >= 0)
			break;
		msleep(10);
	}

	sgm7220_update_reg(chip->client, SGM7220_REG_CC_CTRL_45,
			   0, SGM7220_DISABLE_RD_RP);
	sgm7220_update_reg(chip->client, SGM7220_REG_CSR_0A,
			   SGM7220_MODE_UFP, SGM7220_MODE_SELECT_MASK);
	ret = sgm7220_update_reg(chip->client, SGM7220_REG_CSR_0A,
				 0, SGM7220_DISABLE_TERM);

	return ret < 0 ? ret : 0;
}
EXPORT_SYMBOL(sgm7220_set_sinkonly);

/* Remove both Rp and Rd from CC (port appears open). */
int sgm7220_set_cc_open(struct tcpc_device *tcpc)
{
	struct sgm7220_chip *chip;
	int ret;

	if (!tcpc)
		return -EINVAL;

	chip = tcpc_get_dev_data(tcpc);
	if (!chip)
		return -ENODEV;

	sgm7220_update_reg(chip->client, SGM7220_REG_CSR_0A,
			   SGM7220_DISABLE_TERM, SGM7220_DISABLE_TERM);
	sgm7220_update_reg(chip->client, SGM7220_REG_CC_CTRL_45,
			   SGM7220_DISABLE_RD_RP, SGM7220_DISABLE_RD_RP);
	ret = sgm7220_update_reg(chip->client, SGM7220_REG_CSR_0A,
				 0, SGM7220_DISABLE_TERM);

	return ret < 0 ? ret : 0;
}
EXPORT_SYMBOL(sgm7220_set_cc_open);

/* ------------------------------------------------------------------ */
/* IRQ handling                                                       */
/* ------------------------------------------------------------------ */

static void sgm7220_update_status(struct sgm7220_chip *chip, u8 reg8, u8 reg9)
{
	chip->cur_mode_detect = (reg8 & SGM7220_CURRENT_MODE_DET_MASK) >>
				SGM7220_CURRENT_MODE_DET_SHIFT;
	chip->accessory = (reg8 & SGM7220_ACCESSORY_MASK) >>
			  SGM7220_ACCESSORY_SHIFT;
	chip->active_cable = reg8 & SGM7220_ACTIVE_CABLE_MASK;
	chip->attach_state = (reg9 & SGM7220_ATTACHED_STATE_MASK) >>
			     SGM7220_ATTACHED_STATE_SHIFT;
	chip->cable_dir = (reg9 & SGM7220_CABLE_DIR_MASK) >>
			  SGM7220_CABLE_DIR_SHIFT;
}

static void sgm7220_notify_attach(struct tcpc_device *tcpc, uint8_t new_state)
{
	tcpc->typec_attach_old = tcpc->typec_attach_new;
	tcpc->typec_attach_new = new_state;
	tcpci_notify_typec_state(tcpc);
}

static void sgm7220_irq_work_handler(struct kthread_work *work)
{
	struct sgm7220_chip *chip =
		container_of(work, struct sgm7220_chip, irq_work);
	struct tcpc_device *tcpc = chip->tcpc;
	u32 pre_state = chip->irq_pre_attach_state;
	uint16_t power_status = 0;
	u8 reg8 = 0, reg9 = 0;
	int ret;

	down(&chip->suspend_lock);
	tcpci_lock_typec(tcpc);

	ret = sgm7220_read_reg(chip->client, SGM7220_REG_CSR_08, &reg8);
	if (ret < 0)
		goto out;
	ret = sgm7220_read_reg(chip->client, SGM7220_REG_CSR_09, &reg9);
	if (ret < 0)
		goto out;

	sgm7220_update_status(chip, reg8, reg9);

	pr_info("%s: reg8=0x%02x reg9=0x%02x state=%u dir=%u\n", __func__,
		reg8, reg9, chip->attach_state, chip->cable_dir);

	/* Advertise 3.0A only while not acting as a source */
	if (chip->attach_state == SGM7220_STATE_ATTACHED_SRC ||
	    chip->attach_state == SGM7220_STATE_ATTACHED_ACC)
		sgm7220_update_reg(chip->client, SGM7220_REG_CSR_08,
				   0, SGM7220_CURRENT_MODE_ADV_MASK);
	else
		sgm7220_update_reg(chip->client, SGM7220_REG_CSR_08,
				   SGM7220_CURRENT_MODE_ADV_HIGH,
				   SGM7220_CURRENT_MODE_ADV_MASK);

	ret = tcpci_get_power_status(tcpc, &power_status);
	if (ret < 0)
		goto out;

	switch (chip->attach_state) {
	case SGM7220_STATE_NOT_ATTACHED:
		if (pre_state != SGM7220_STATE_NOT_ATTACHED) {
			sgm7220_notify_attach(tcpc, TYPEC_UNATTACHED);
			tcpci_source_vbus(tcpc, TCP_VBUS_CTRL_TYPEC,
					  TCPC_VBUS_SOURCE_0V, 0);
		}
		break;
	case SGM7220_STATE_ATTACHED_SNK:
		if (pre_state != SGM7220_STATE_ATTACHED_SNK) {
			sgm7220_notify_attach(tcpc, TYPEC_ATTACHED_SNK);
			tcpci_source_vbus(tcpc, TCP_VBUS_CTRL_TYPEC,
					  TCPC_VBUS_SOURCE_0V, 0);
		}
		break;
	case SGM7220_STATE_ATTACHED_SRC:
		if (pre_state != SGM7220_STATE_ATTACHED_SRC) {
			sgm7220_notify_attach(tcpc, TYPEC_ATTACHED_SRC);
			tcpci_source_vbus(tcpc, TCP_VBUS_CTRL_TYPEC,
					  TCPC_VBUS_SOURCE_5V, -1);
		}
		break;
	case SGM7220_STATE_ATTACHED_ACC:
		if (pre_state != SGM7220_STATE_ATTACHED_ACC)
			sgm7220_notify_attach(tcpc, TYPEC_ATTACHED_AUDIO);
		break;
	default:
		break;
	}

	if (tcpc->typec_attach_new == TYPEC_UNATTACHED) {
		tcpc->typec_role = tcpc->typec_role_new;
		if (tcpc->typec_role == TYPEC_ROLE_SNK)
			tcpci_set_cc(tcpc, TYPEC_CC_RD);
		else if (tcpc->typec_role == TYPEC_ROLE_DRP)
			tcpci_set_cc(tcpc, TYPEC_CC_DRP);
	}

	chip->irq_pre_attach_state = chip->attach_state;
	tcpc->typec_polarity = chip->cable_dir ? 1 : 0;

out:
	/* clear chip interrupt (W1C) */
	sgm7220_update_reg(chip->client, SGM7220_REG_CSR_09,
			   SGM7220_INTERRUPT_STATUS,
			   SGM7220_INTERRUPT_STATUS);
	tcpci_unlock_typec(tcpc);
	up(&chip->suspend_lock);
}

static irqreturn_t sgm7220_intr_handler(int irq, void *data)
{
	struct sgm7220_chip *chip = data;

	__pm_wakeup_event(chip->irq_wake_lock, SGM7220_IRQ_WAKE_TIME);
	kthread_queue_work(&chip->irq_worker, &chip->irq_work);

	return IRQ_HANDLED;
}

static int sgm7220_init_alert(struct tcpc_device *tcpc)
{
	struct sgm7220_chip *chip = tcpc_get_dev_data(tcpc);
	struct sched_param param = { .sched_priority = MAX_RT_PRIO - 1 };
	char *name;
	int len;
	int ret;

	len = strlen(chip->tcpc_desc->name);
	name = devm_kzalloc(chip->dev, len + 5, GFP_KERNEL);
	if (!name)
		return -ENOMEM;

	snprintf(name, len + 5, "%s-IRQ", chip->tcpc_desc->name);

	pr_info("%s name = %s, gpio = %d\n", __func__,
		chip->tcpc_desc->name, chip->irq_gpio);

	if (!gpio_is_valid(chip->irq_gpio)) {
		pr_err("%s: invalid irq gpio %d\n", __func__, chip->irq_gpio);
		goto init_alert_err;
	}

	ret = devm_gpio_request(chip->dev, chip->irq_gpio, name);
	if (ret < 0) {
		pr_err("Error: failed to request GPIO%d (ret = %d)\n",
		       chip->irq_gpio, ret);
		goto init_alert_err;
	}

	ret = gpio_direction_input(chip->irq_gpio);
	if (ret < 0) {
		pr_err("Error: failed to set GPIO%d as input pin(ret = %d)\n",
		       chip->irq_gpio, ret);
		goto init_alert_err;
	}

	chip->irq = gpio_to_irq(chip->irq_gpio);
	if (chip->irq <= 0) {
		pr_err("%s gpio to irq fail, chip->irq(%d)\n",
		       __func__, chip->irq);
		goto init_alert_err;
	}

	pr_info("%s : IRQ number = %d\n", __func__, chip->irq);

	kthread_init_worker(&chip->irq_worker);
	chip->irq_worker_task = kthread_run(kthread_worker_fn,
					    &chip->irq_worker, "%s",
					    chip->tcpc_desc->name);
	if (IS_ERR(chip->irq_worker_task)) {
		pr_err("Error: Could not create tcpc task\n");
		goto init_alert_err;
	}

	sched_setscheduler(chip->irq_worker_task, SCHED_FIFO, &param);
	kthread_init_work(&chip->irq_work, sgm7220_irq_work_handler);

	ret = request_irq(chip->irq, sgm7220_intr_handler,
			  IRQF_TRIGGER_FALLING | IRQF_NO_SUSPEND |
			  IRQF_NO_THREAD, name, chip);
	if (ret < 0) {
		pr_err("Error: failed to request irq%d (gpio = %d, ret = %d)\n",
		       chip->irq, chip->irq_gpio, ret);
		kthread_stop(chip->irq_worker_task);
		goto init_alert_err;
	}

	enable_irq_wake(chip->irq);
	return 0;

init_alert_err:
	chip->irq = 0;
	return -EINVAL;
}

/* ------------------------------------------------------------------ */
/* tcpc_ops                                                           */
/* ------------------------------------------------------------------ */

static int sgm7220_tcpc_init(struct tcpc_device *tcpc, bool sw_reset)
{
	struct sgm7220_chip *chip = tcpc_get_dev_data(tcpc);
	int ret;

	if (sw_reset)
		sgm7220_update_reg(chip->client, SGM7220_REG_CSR_0A,
				   SGM7220_I2C_SOFT_RESET,
				   SGM7220_I2C_SOFT_RESET);

	/* DRP duty / default mode as programmed by stock */
	ret = sgm7220_write_reg(chip->client, SGM7220_REG_CSR_0A, 0x02);
	if (ret < 0)
		return ret;

	sgm7220_update_reg(chip->client, SGM7220_REG_CSR_09,
			   0x01, 0x01);
	sgm7220_update_reg(chip->client, SGM7220_REG_CSR_08,
			   SGM7220_CURRENT_MODE_ADV_HIGH,
			   SGM7220_CURRENT_MODE_ADV_MASK);

	tcpci_alert_status_clear(tcpc, 0xffffffff);

	/* Process the initial attach state once */
	__pm_wakeup_event(chip->irq_wake_lock, SGM7220_IRQ_WAKE_TIME);
	kthread_queue_work(&chip->irq_worker, &chip->irq_work);

	return 0;
}

static int sgm7220_alert_status_clear(struct tcpc_device *tcpc, uint32_t mask)
{
	struct sgm7220_chip *chip = tcpc_get_dev_data(tcpc);

	sgm7220_update_reg(chip->client, SGM7220_REG_CSR_09,
			   SGM7220_INTERRUPT_STATUS,
			   SGM7220_INTERRUPT_STATUS);
	return 0;
}

static int sgm7220_fault_status_clear(struct tcpc_device *tcpc, uint8_t status)
{
	return 0;
}

static int sgm7220_get_alert_mask(struct tcpc_device *tcpc, uint32_t *mask)
{
	*mask = TCPC_V10_REG_ALERT_CC_STATUS |
		TCPC_V10_REG_ALERT_POWER_STATUS |
		SGM7220_ALERT_EXT_ACCESSORY;
	return 0;
}

static int sgm7220_get_alert_status(struct tcpc_device *tcpc, uint32_t *alert)
{
	struct sgm7220_chip *chip = tcpc_get_dev_data(tcpc);

	*alert = 0;

	if (chip->cur_mode_detect != chip->pre_cur_mode_detect ||
	    chip->accessory != chip->pre_accessory ||
	    chip->active_cable != chip->pre_active_cable ||
	    chip->attach_state != chip->pre_attach_state ||
	    chip->cable_dir != chip->pre_cable_dir)
		*alert |= TCPC_V10_REG_ALERT_CC_STATUS;

	if ((chip->attach_state == SGM7220_STATE_ATTACHED_SRC ||
	     chip->attach_state == SGM7220_STATE_ATTACHED_SNK) &&
	    chip->attach_state != chip->pre_attach_state)
		*alert |= TCPC_V10_REG_ALERT_POWER_STATUS;

	if (chip->accessory != chip->pre_accessory)
		*alert |= SGM7220_ALERT_EXT_ACCESSORY;

	chip->pre_cur_mode_detect = chip->cur_mode_detect;
	chip->pre_accessory = chip->accessory;
	chip->pre_active_cable = chip->active_cable;
	chip->pre_attach_state = chip->attach_state;
	chip->pre_cable_dir = chip->cable_dir;

	return 0;
}

static int sgm7220_get_power_status(struct tcpc_device *tcpc,
				    uint16_t *pwr_status)
{
	struct sgm7220_chip *chip = tcpc_get_dev_data(tcpc);
	u8 val = 0;
	int ret;

	ret = sgm7220_read_reg(chip->client, SGM7220_REG_CSR_09, &val);
	if (ret < 0)
		return ret;

	/*
	 * SGM7220 has no VBUS detect. Stock maps CSR_09 bit7 (high bit of
	 * ATTACHED_STATE, i.e. state 2/3 = attached as UFP/accessory) onto
	 * VBUS_PRES (bit2): (reg >> 5) & BIT(2) == reg & BIT(7).
	 */
	*pwr_status = (val & BIT(7)) ? TCPC_REG_POWER_STATUS_VBUS_PRES : 0;
	return 0;
}

static int sgm7220_get_fault_status(struct tcpc_device *tcpc, uint8_t *status)
{
	*status = 0;
	return 0;
}

static int sgm7220_get_cc(struct tcpc_device *tcpc, int *cc1, int *cc2)
{
	struct sgm7220_chip *chip = tcpc_get_dev_data(tcpc);
	int *cc_act, *cc_other;
	int act = TYPEC_CC_VOLT_OPEN, other = TYPEC_CC_VOLT_OPEN;

	*cc1 = TYPEC_CC_VOLT_OPEN;
	*cc2 = TYPEC_CC_VOLT_OPEN;

	if (chip->attach_state == SGM7220_STATE_NOT_ATTACHED)
		return 0;

	if (chip->cable_dir) {
		cc_act = cc1;
		cc_other = cc2;
	} else {
		cc_act = cc2;
		cc_other = cc1;
	}

	switch (chip->attach_state) {
	case SGM7220_STATE_ATTACHED_SRC:
		/* stock: active cable reports Ra, otherwise Rd */
		act = chip->active_cable ? TYPEC_CC_VOLT_RA : TYPEC_CC_VOLT_RD;
		break;
	case SGM7220_STATE_ATTACHED_ACC:
		if (chip->accessory == SGM7220_ACC_DEBUG_SNK) {
			act = TYPEC_CC_VOLT_RD;
			other = TYPEC_CC_VOLT_RD;
		} else if (chip->accessory == SGM7220_ACC_AUDIO ||
			   chip->accessory == SGM7220_ACC_AUDIO_CHARGED) {
			act = TYPEC_CC_VOLT_RA;
			other = TYPEC_CC_VOLT_RA;
		}
		break;
	case SGM7220_STATE_ATTACHED_SNK:
		if (chip->cur_mode_detect == SGM7220_CUR_MODE_HIGH)
			act = TYPEC_CC_VOLT_SNK_3_0;
		else if (chip->cur_mode_detect == SGM7220_CUR_MODE_MID)
			act = TYPEC_CC_VOLT_SNK_1_5;
		else
			act = TYPEC_CC_VOLT_SNK_DFT;
		break;
	default:
		break;
	}

	if (chip->attach_state == SGM7220_STATE_ATTACHED_SNK) {
		if (act != TYPEC_CC_VOLT_OPEN)
			act |= TYPEC_CC_VOLT_ACT_AS_SINK;
		if (other != TYPEC_CC_VOLT_OPEN)
			other |= TYPEC_CC_VOLT_ACT_AS_SINK;
	}

	*cc_act = act;
	*cc_other = other;

	return 0;
}

static int sgm7220_set_cc(struct tcpc_device *tcpc, int pull)
{
	struct sgm7220_chip *chip = tcpc_get_dev_data(tcpc);
	u8 mode;
	u8 val = 0;
	int ret;

	switch (pull & 0x07) {
	case TYPEC_CC_RD:
		mode = SGM7220_MODE_UFP;
		break;
	case TYPEC_CC_RP:
		mode = SGM7220_MODE_DFP;
		break;
	default:
		mode = SGM7220_MODE_DRP;
		break;
	}

	sgm7220_update_reg(chip->client, SGM7220_REG_CSR_0A,
			   SGM7220_DISABLE_TERM, SGM7220_DISABLE_TERM);
	sgm7220_update_reg(chip->client, SGM7220_REG_CSR_0A,
			   mode, SGM7220_MODE_SELECT_MASK);
	sgm7220_read_reg(chip->client, SGM7220_REG_CSR_0A, &val);
	pr_info("%s: pull=%d reg0a=0x%02x\n", __func__, pull, val);
	ret = sgm7220_update_reg(chip->client, SGM7220_REG_CSR_0A,
				 0, SGM7220_DISABLE_TERM);

	return ret < 0 ? ret : 0;
}

static int sgm7220_set_polarity(struct tcpc_device *tcpc, int polarity)
{
	/* orientation is handled by the chip */
	return 0;
}

static int sgm7220_set_low_rp_duty(struct tcpc_device *tcpc, bool low_rp)
{
	struct sgm7220_chip *chip = tcpc_get_dev_data(tcpc);

	/*
	 * CSR_09[2:1] = DRP_DUTY_CYCLE: 00 = 30%, 01 = 40%, 10 = 50%,
	 * 11 = 60%. Low Rp duty -> 30%, normal -> 40%. (Stock wrote 0x20
	 * under mask 0x06, which never changed the field.)
	 */
	sgm7220_update_reg(chip->client, SGM7220_REG_CSR_09,
			   low_rp ? SGM7220_DRP_DUTY_30 : SGM7220_DRP_DUTY_40,
			   SGM7220_DRP_DUTY_MASK);
	return 0;
}

static int sgm7220_set_vconn(struct tcpc_device *tcpc, int enable)
{
	/* no VCONN switch on SGM7220 */
	return 0;
}

static int sgm7220_tcpc_deinit(struct tcpc_device *tcpc)
{
	struct sgm7220_chip *chip = tcpc_get_dev_data(tcpc);

	sgm7220_set_cc(tcpc, TYPEC_CC_RD);
	/* re-enable CC terminations: clear CC_CTRL_45[2] */
	sgm7220_update_reg(chip->client, SGM7220_REG_CC_CTRL_45,
			   0, SGM7220_DISABLE_RD_RP);
	return 0;
}

static struct tcpc_ops sgm7220_tcpc_ops = {
	.init = sgm7220_tcpc_init,
	.alert_status_clear = sgm7220_alert_status_clear,
	.fault_status_clear = sgm7220_fault_status_clear,
	.get_alert_mask = sgm7220_get_alert_mask,
	.get_alert_status = sgm7220_get_alert_status,
	.get_power_status = sgm7220_get_power_status,
	.get_fault_status = sgm7220_get_fault_status,
	.get_cc = sgm7220_get_cc,
	.set_cc = sgm7220_set_cc,
	.set_polarity = sgm7220_set_polarity,
	.set_low_rp_duty = sgm7220_set_low_rp_duty,
	.set_vconn = sgm7220_set_vconn,
	.deinit = sgm7220_tcpc_deinit,
};

/* ------------------------------------------------------------------ */
/* sysfs: register dump                                               */
/* ------------------------------------------------------------------ */

static const u8 sgm7220_dump_regs[] = {
	SGM7220_REG_CSR_08, SGM7220_REG_CSR_09, SGM7220_REG_CSR_0A,
	SGM7220_REG_CC_CTRL_45, SGM7220_REG_DEVICE_ID,
};

static ssize_t sgm7220_regdump_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	struct i2c_client *client = to_i2c_client(dev);
	ssize_t len = 0;
	u8 val;
	int i;

	for (i = 0; i < ARRAY_SIZE(sgm7220_dump_regs); i++) {
		val = 0;
		if (sgm7220_read_reg(client, sgm7220_dump_regs[i], &val) < 0)
			continue;
		len += scnprintf(buf + len, PAGE_SIZE - len,
				 "reg[0x%02x] = 0x%02x\n",
				 sgm7220_dump_regs[i], val);
	}

	return len;
}

static ssize_t sgm7220_regdump_store(struct device *dev,
				     struct device_attribute *attr,
				     const char *buf, size_t count)
{
	struct i2c_client *client = to_i2c_client(dev);
	unsigned int reg, val;

	if (sscanf(buf, "%x %x", &reg, &val) != 2 || reg > 0xff || val > 0xff)
		return -EINVAL;

	if (sgm7220_write_reg(client, (u8)reg, (u8)val) < 0)
		return -EIO;

	return count;
}

static DEVICE_ATTR(sgm7220_regdump, 0644,
		   sgm7220_regdump_show, sgm7220_regdump_store);

/* ------------------------------------------------------------------ */
/* Probe                                                              */
/* ------------------------------------------------------------------ */

static int sgm7220_parse_dt(struct sgm7220_chip *chip, struct device *dev)
{
	struct device_node *np;
	int ret;

	np = of_find_node_by_name(NULL, "usb_type_c_sgm7220");
	if (!np) {
		pr_err("%s find node usb_type_c_sgm7220 fail\n", __func__);
		np = dev->of_node;
	}

	ret = of_get_named_gpio(np, "sgm7220,intr_gpio", 0);
	if (ret < 0 && np != dev->of_node)
		ret = of_get_named_gpio(dev->of_node, "sgm7220,intr_gpio", 0);
	if (ret < 0) {
		pr_err("%s no sgm7220,intr_gpio info\n", __func__);
		chip->irq_gpio = -EINVAL;
	} else {
		chip->irq_gpio = ret;
	}

	if (np != dev->of_node)
		of_node_put(np);

	return 0;
}

static int sgm7220_tcpcdev_init(struct sgm7220_chip *chip, struct device *dev)
{
	struct tcpc_desc *desc;
	struct device_node *np = dev->of_node;
	const char *name = "default";
	u32 val, len;

	dev_info(dev, "%s\n", __func__);

	desc = devm_kzalloc(dev, sizeof(*desc), GFP_KERNEL);
	if (!desc)
		return -ENOMEM;

	if (of_property_read_u32(np, "sgm7220-tcpc,role_def", &val) >= 0) {
		if (val == TYPEC_ROLE_UNKNOWN || val >= TYPEC_ROLE_NR)
			desc->role_def = TYPEC_ROLE_DRP;
		else
			desc->role_def = val;
	} else {
		dev_info(dev, "use default Role DRP\n");
		desc->role_def = TYPEC_ROLE_DRP;
	}

	if (of_property_read_u32(np, "sgm7220-tcpc,notifier_supply_num",
				 &val) >= 0)
		desc->notifier_supply_num = val;
	else
		desc->notifier_supply_num = 0;

	if (of_property_read_u32(np, "sgm7220-tcpc,rp_level", &val) >= 0) {
		switch (val) {
		case TYPEC_RP_DFT:
		case TYPEC_RP_1_5:
		case TYPEC_RP_3_0:
			desc->rp_lvl = val;
			break;
		default:
			break;
		}
	}

#ifdef CONFIG_TCPC_VCONN_SUPPLY_MODE
	if (of_property_read_u32(np, "sgm7220-tcpc,vconn_supply", &val) >= 0) {
		if (val >= TCPC_VCONN_SUPPLY_NR)
			desc->vconn_supply = TCPC_VCONN_SUPPLY_ALWAYS;
		else
			desc->vconn_supply = val;
	} else {
		dev_info(dev, "use default VconnSupply\n");
		desc->vconn_supply = TCPC_VCONN_SUPPLY_ALWAYS;
	}
#endif /* CONFIG_TCPC_VCONN_SUPPLY_MODE */

	if (of_property_read_string(np, "sgm7220-tcpc,name", &name) < 0)
		dev_info(dev, "use default name\n");

	len = strlen(name);
	desc->name = devm_kzalloc(dev, len + 1, GFP_KERNEL);
	if (!desc->name)
		return -ENOMEM;
	strlcpy((char *)desc->name, name, len + 1);

	chip->tcpc_desc = desc;

	chip->tcpc = tcpc_device_register(dev, desc, &sgm7220_tcpc_ops, chip);
	if (IS_ERR_OR_NULL(chip->tcpc))
		return -EINVAL;

	chip->tcpc->tcpc_flags = TCPC_FLAGS_LPM_WAKEUP_WATCHDOG;
	chip->tcpc->typec_attach_old = TYPEC_UNATTACHED;
	chip->tcpc->typec_attach_new = TYPEC_UNATTACHED;

	return 0;
}

static int sgm7220_i2c_probe(struct i2c_client *client,
			     const struct i2c_device_id *id)
{
	struct sgm7220_chip *chip;
	u8 chip_id = 0;
	int ret;

	pr_info("%s (%s)\n", __func__, SGM7220_DRV_VERSION);

	if (sgm7220_probe_cnt >= 1) {
		pr_info("second probe_sgm7220 run...\n");
		return 0;
	}

	if (i2c_check_functionality(client->adapter,
				    I2C_FUNC_SMBUS_I2C_BLOCK |
				    I2C_FUNC_SMBUS_BYTE_DATA))
		pr_info("I2C functionality : OK...\n");
	else
		pr_info("I2C functionality check : failuare...\n");

	chip = devm_kzalloc(&client->dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;

	if (!client->dev.of_node) {
		dev_err(&client->dev, "no dts node\n");
		return -ENODEV;
	}

	sgm7220_parse_dt(chip, &client->dev);

	chip->dev = &client->dev;
	chip->client = client;
	sema_init(&chip->io_lock, 1);
	sema_init(&chip->suspend_lock, 1);
	mutex_init(&chip->i2c_rw_lock);
	i2c_set_clientdata(client, chip);

	ret = sgm7220_read_reg(client, SGM7220_REG_DEVICE_ID, &chip_id);
	if (ret < 0) {
		dev_err(&client->dev, "read chip ID fail\n");
		return -EIO;
	}
	chip->chip_id = chip_id;

	ret = device_create_file(&client->dev, &dev_attr_sgm7220_regdump);
	if (ret < 0) {
		dev_err(&client->dev, "create regdump attr fail\n");
		return -ENODEV;
	}

	chip->irq_wake_lock =
		wakeup_source_register(chip->dev, "sgm7220_irq_wakelock");

	pr_info("sgm7220_chipID = 0x%0x\n", chip->chip_id);

	ret = sgm7220_tcpcdev_init(chip, &client->dev);
	if (ret < 0) {
		dev_err(&client->dev, "sgm7220 tcpc dev init fail\n");
		goto err_tcpc_reg;
	}

	ret = sgm7220_init_alert(chip->tcpc);
	if (ret < 0) {
		pr_err("sgm7220 init alert fail\n");
		goto err_irq_init;
	}

	sgm7220_probe_cnt++;
	tcpc_schedule_init_work(chip->tcpc);
	sgm7220_probe_done = true;
	sgm7220_set_sinkonly(chip->tcpc);

	pr_info("%s probe OK!\n", __func__);
	return 0;

err_irq_init:
	tcpc_device_unregister(chip->dev, chip->tcpc);
	chip->tcpc = NULL;
err_tcpc_reg:
	wakeup_source_unregister(chip->irq_wake_lock);
	device_remove_file(&client->dev, &dev_attr_sgm7220_regdump);
	return ret;
}

static int sgm7220_i2c_remove(struct i2c_client *client)
{
	struct sgm7220_chip *chip = i2c_get_clientdata(client);

	if (chip) {
		if (chip->irq)
			free_irq(chip->irq, chip);
		if (!IS_ERR_OR_NULL(chip->irq_worker_task))
			kthread_stop(chip->irq_worker_task);
		if (chip->tcpc)
			tcpc_device_unregister(chip->dev, chip->tcpc);
		wakeup_source_unregister(chip->irq_wake_lock);
		device_remove_file(&client->dev, &dev_attr_sgm7220_regdump);
	}
	sgm7220_probe_done = false;
	sgm7220_probe_cnt = 0;

	return 0;
}

static void sgm7220_shutdown(struct i2c_client *client)
{
	struct sgm7220_chip *chip = i2c_get_clientdata(client);

	if (chip && chip->tcpc) {
		if (chip->irq)
			disable_irq(chip->irq);
		tcpm_shutdown(chip->tcpc);
	}
}

#ifdef CONFIG_PM
static int sgm7220_i2c_suspend(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct sgm7220_chip *chip = i2c_get_clientdata(client);

	if (chip)
		down(&chip->suspend_lock);

	return 0;
}

static int sgm7220_i2c_resume(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct sgm7220_chip *chip = i2c_get_clientdata(client);

	if (chip)
		up(&chip->suspend_lock);

	return 0;
}

static const struct dev_pm_ops sgm7220_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(sgm7220_i2c_suspend, sgm7220_i2c_resume)
};
#define SGM7220_PM_OPS	(&sgm7220_pm_ops)
#else
#define SGM7220_PM_OPS	(NULL)
#endif /* CONFIG_PM */

static const struct i2c_device_id sgm7220_id_table[] = {
	{ "sgm7220", 0 },
	{ },
};
MODULE_DEVICE_TABLE(i2c, sgm7220_id_table);

static const struct of_device_id sgm7220_match_table[] = {
	{ .compatible = "sgm,usb_type_c", },
	{ },
};
MODULE_DEVICE_TABLE(of, sgm7220_match_table);

static struct i2c_driver sgm7220_driver = {
	.driver = {
		.name = "usb_type_c_sgm7220",
		.owner = THIS_MODULE,
		.of_match_table = sgm7220_match_table,
		.pm = SGM7220_PM_OPS,
	},
	.probe = sgm7220_i2c_probe,
	.remove = sgm7220_i2c_remove,
	.shutdown = sgm7220_shutdown,
	.id_table = sgm7220_id_table,
};

static int __init sgm7220_init(void)
{
	struct device_node *np;

	pr_info("%s (%s): initializing...\n", __func__, SGM7220_DRV_VERSION);
	np = of_find_node_by_name(NULL, "usb_type_c_sgm7220");
	if (np) {
		pr_info("usb_type_c node found...\n");
		of_node_put(np);
	} else {
		pr_info("usb_type_c node not found...\n");
	}

	return i2c_add_driver(&sgm7220_driver);
}
subsys_initcall(sgm7220_init);

static void __exit sgm7220_exit(void)
{
	i2c_del_driver(&sgm7220_driver);
}
module_exit(sgm7220_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("SGM7220 USB Type-C Port Controller Driver");
MODULE_VERSION(SGM7220_DRV_VERSION);
