/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Prisemi PSC5415E switching charger register definitions.
 * Register map is compatible with the HL7005/FAN5405 family.
 */

#ifndef _PSC5415E_SW_H_
#define _PSC5415E_SW_H_

#include <linux/types.h>

#define PSC5415E_CON0		0x00
#define PSC5415E_CON1		0x01
#define PSC5415E_CON2		0x02
#define PSC5415E_CON3		0x03
#define PSC5415E_CON4		0x04
#define PSC5415E_CON5		0x05
#define PSC5415E_CON6		0x06
#define PSC5415E_REG_NUM	7

/* Vendor specific register written once during hardware init */
#define PSC5415E_REG51		0x51

/* CON3 vendor code values */
#define PSC5415E_VENDER_CODE	7
#define PSC5415E_HL7005_CODE	2

/* CON0 */
#define PSC_CON0_TMR_RST_MASK		0x01
#define PSC_CON0_TMR_RST_SHIFT		7
#define PSC_CON0_OTG_MASK		0x01
#define PSC_CON0_OTG_SHIFT		7
#define PSC_CON0_EN_STAT_MASK		0x01
#define PSC_CON0_EN_STAT_SHIFT		6
#define PSC_CON0_STAT_MASK		0x03
#define PSC_CON0_STAT_SHIFT		4
#define PSC_CON0_BOOST_MASK		0x01
#define PSC_CON0_BOOST_SHIFT		3
#define PSC_CON0_FAULT_MASK		0x07
#define PSC_CON0_FAULT_SHIFT		0

/* CON0 STAT values */
#define PSC_STAT_READY			0
#define PSC_STAT_CHARGING		1
#define PSC_STAT_DONE			2
#define PSC_STAT_FAULT			3

/* CON1 */
#define PSC_CON1_LIN_LIMIT_MASK		0x03
#define PSC_CON1_LIN_LIMIT_SHIFT	6
#define PSC_CON1_LOW_V_MASK		0x03
#define PSC_CON1_LOW_V_SHIFT		4
#define PSC_CON1_TE_MASK		0x01
#define PSC_CON1_TE_SHIFT		3
#define PSC_CON1_CE_MASK		0x01
#define PSC_CON1_CE_SHIFT		2
#define PSC_CON1_HZ_MODE_MASK		0x01
#define PSC_CON1_HZ_MODE_SHIFT		1
#define PSC_CON1_OPA_MODE_MASK		0x01
#define PSC_CON1_OPA_MODE_SHIFT		0

/* CON2 */
#define PSC_CON2_OREG_MASK		0x3F
#define PSC_CON2_OREG_SHIFT		2
#define PSC_CON2_OTG_PL_MASK		0x01
#define PSC_CON2_OTG_PL_SHIFT		1
#define PSC_CON2_OTG_EN_MASK		0x01
#define PSC_CON2_OTG_EN_SHIFT		0

/* CON3 */
#define PSC_CON3_VENDER_CODE_MASK	0x07
#define PSC_CON3_VENDER_CODE_SHIFT	5
#define PSC_CON3_PIN_MASK		0x03
#define PSC_CON3_PIN_SHIFT		3
#define PSC_CON3_REVISION_MASK		0x07
#define PSC_CON3_REVISION_SHIFT		0

/* CON4 */
#define PSC_CON4_RESET_MASK		0x01
#define PSC_CON4_RESET_SHIFT		7
#define PSC_CON4_I_CHR_MASK		0x07
#define PSC_CON4_I_CHR_SHIFT		4
#define PSC_CON4_I_TERM_MASK		0x07
#define PSC_CON4_I_TERM_SHIFT		0

/* CON5 */
#define PSC_CON5_ADD20MV_MASK		0x01
#define PSC_CON5_ADD20MV_SHIFT		7
#define PSC_CON5_DIS_VREG_MASK		0x01
#define PSC_CON5_DIS_VREG_SHIFT		6
#define PSC_CON5_IO_LEVEL_MASK		0x01
#define PSC_CON5_IO_LEVEL_SHIFT		5
#define PSC_CON5_SP_STATUS_MASK		0x01
#define PSC_CON5_SP_STATUS_SHIFT	4
#define PSC_CON5_EN_LEVEL_MASK		0x01
#define PSC_CON5_EN_LEVEL_SHIFT		3
#define PSC_CON5_VSP_MASK		0x07
#define PSC_CON5_VSP_SHIFT		0

/* CON6 */
#define PSC_CON6_ISAFE_MASK		0x07
#define PSC_CON6_ISAFE_SHIFT		4
#define PSC_CON6_VSAFE_MASK		0x0F
#define PSC_CON6_VSAFE_SHIFT		0

/* CON2 OREG codes used by the stock CV selection */
#define PSC5415E_OREG_4100MV		0x00
#define PSC5415E_OREG_4200MV		0x02
#define PSC5415E_OREG_4350MV		0x24
#define PSC5415E_OREG_4400MV		0x2D

/* Exported helpers */
extern unsigned int psc5415e_get_charging_status(void);
extern int psc5415e_read_interface(unsigned char reg_num, unsigned char *val,
				   unsigned char mask, unsigned char shift);
extern int psc5415e_config_interface(unsigned char reg_num, unsigned char val,
				     unsigned char mask, unsigned char shift);
extern int psc5415e_reg_config_interface(unsigned char reg_num,
					 unsigned char val);
extern void psc5415e_set_add20mV_vreg(unsigned int val);
extern void psc5415e_set_dis_vreg(unsigned int val);
extern void psc5415e_set_io_level(unsigned int val);

#endif /* _PSC5415E_SW_H_ */
