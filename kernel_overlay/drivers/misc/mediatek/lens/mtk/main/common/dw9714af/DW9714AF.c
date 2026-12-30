// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2019 MediaTek Inc.
 * Dual-protocol DW9714AF VCM driver matching DOOV M2 stock hardware.
 */

#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/i2c.h>
#include <linux/uaccess.h>

#include "lens_info.h"

#define AF_DRVNAME "DW9714AF_DRV"
#define AF_I2C_SLAVE_ADDR 0x18

#define AF_DEBUG
#ifdef AF_DEBUG
#define LOG_INF(format, args...)                                               \
	pr_debug(AF_DRVNAME " [%s] " format, __func__, ##args)
#else
#define LOG_INF(format, args...)
#endif

static struct i2c_client *g_pstAF_I2Cclient;
static int *g_pAF_Opened;
static spinlock_t *g_pAF_SpinLock;

static unsigned long g_u4AF_INF;
static unsigned long g_u4AF_MACRO = 1023;
static unsigned long g_u4CurrPosition;
static int g_s4VcmMode = 1; /* 1=unprobed, -1=0xC0 2-byte, 0=reg 0x03/0x04 */

static void detectVcmMode(void)
{
	char reg0 = 0x00;
	unsigned char val = 0;
	int ret;

	if (!g_pstAF_I2Cclient)
		return;

	g_pstAF_I2Cclient->addr = AF_I2C_SLAVE_ADDR >> 1;
	ret = i2c_master_send(g_pstAF_I2Cclient, &reg0, 1);
	if (ret >= 0)
		ret = i2c_master_recv(g_pstAF_I2Cclient, &val, 1);

	g_s4VcmMode = (val < 0xf0) ? -1 : 0;
	pr_info("DW9714AF: probe reg0=0x%02x ret=%d mode=%s\n",
		val, ret, g_s4VcmMode ? "0xC0" : "reg03_04");
}

static int s4AF_ReadReg(unsigned short *a_pu2Result)
{
	int i4RetValue = 0;
	char pBuff[2] = {0, 0};

	if (g_s4VcmMode == 1)
		detectVcmMode();

	g_pstAF_I2Cclient->addr = AF_I2C_SLAVE_ADDR >> 1;

	if (g_s4VcmMode != 0) {
		i4RetValue = i2c_master_recv(g_pstAF_I2Cclient, pBuff, 2);
		if (i4RetValue < 0) {
			LOG_INF("I2C read failed!!\n");
			return -1;
		}
		*a_pu2Result = (((u16)(pBuff[0] & 0x03)) << 8) | ((u16)pBuff[1]);
	} else {
		char reg3 = 0x03, reg4 = 0x04;
		char hi = 0, lo = 0;

		i4RetValue = i2c_master_send(g_pstAF_I2Cclient, &reg3, 1);
		if (i4RetValue < 0)
			return -1;
		i4RetValue = i2c_master_recv(g_pstAF_I2Cclient, &hi, 1);
		if (i4RetValue < 0)
			return -1;
		i4RetValue = i2c_master_send(g_pstAF_I2Cclient, &reg4, 1);
		if (i4RetValue < 0)
			return -1;
		i4RetValue = i2c_master_recv(g_pstAF_I2Cclient, &lo, 1);
		if (i4RetValue < 0)
			return -1;
		*a_pu2Result = (((u16)(hi & 0x03)) << 8) | ((u16)(unsigned char)lo);
	}
	return 0;
}

static int s4AF_WriteReg(u16 a_u2Data)
{
	int i4RetValue = 0;

	if (g_s4VcmMode == 1)
		detectVcmMode();

	g_pstAF_I2Cclient->addr = AF_I2C_SLAVE_ADDR >> 1;

	if (g_s4VcmMode != 0) {
		char puSendCmd[2] = {
			(char)(0xc0 | ((a_u2Data >> 8) & 0x03)),
			(char)(a_u2Data & 0xff)
		};
		i4RetValue = i2c_master_send(g_pstAF_I2Cclient, puSendCmd, 2);
	} else {
		char cmd1[2] = { 0x03, (char)((a_u2Data >> 8) & 0x03) };
		char cmd2[2] = { 0x04, (char)(a_u2Data & 0xff) };

		i4RetValue = i2c_master_send(g_pstAF_I2Cclient, cmd1, 2);
		if (i4RetValue >= 0)
			i4RetValue = i2c_master_send(g_pstAF_I2Cclient, cmd2, 2);
	}

	if (i4RetValue < 0) {
		LOG_INF("I2C send failed!!\n");
		return -1;
	}

	return 0;
}

static inline int getAFInfo(__user struct stAF_MotorInfo *pstMotorInfo)
{
	struct stAF_MotorInfo stMotorInfo;

	stMotorInfo.u4MacroPosition = g_u4AF_MACRO;
	stMotorInfo.u4InfPosition = g_u4AF_INF;
	stMotorInfo.u4CurrentPosition = g_u4CurrPosition;
	stMotorInfo.bIsSupportSR = 1;
	stMotorInfo.bIsMotorMoving = 1;

	if (*g_pAF_Opened >= 1)
		stMotorInfo.bIsMotorOpen = 1;
	else
		stMotorInfo.bIsMotorOpen = 0;

	if (copy_to_user(pstMotorInfo, &stMotorInfo,
			 sizeof(struct stAF_MotorInfo)))
		LOG_INF("copy to user failed when getting motor information\n");

	detectVcmMode();

	return 0;
}

static int initAF(void)
{
	unsigned short initPos = 0;

	LOG_INF("+\n");

	if (*g_pAF_Opened == 1) {
		if (s4AF_ReadReg(&initPos) == 0) {
			spin_lock(g_pAF_SpinLock);
			g_u4CurrPosition = (unsigned long)initPos;
			spin_unlock(g_pAF_SpinLock);
		} else {
			spin_lock(g_pAF_SpinLock);
			g_u4CurrPosition = 0;
			spin_unlock(g_pAF_SpinLock);
		}
		spin_lock(g_pAF_SpinLock);
		*g_pAF_Opened = 2;
		spin_unlock(g_pAF_SpinLock);
	}

	LOG_INF("-\n");

	return 0;
}

static inline int moveAF(unsigned long a_u4Position)
{
	int ret = 0;

	if ((a_u4Position > g_u4AF_MACRO) || (a_u4Position < g_u4AF_INF))
		return -EINVAL;

	if (*g_pAF_Opened == 1)
		initAF();

	if (g_u4CurrPosition == a_u4Position)
		return 0;

	if (s4AF_WriteReg((unsigned short)a_u4Position) == 0) {
		spin_lock(g_pAF_SpinLock);
		g_u4CurrPosition = a_u4Position;
		spin_unlock(g_pAF_SpinLock);
		ret = 0;
	} else {
		LOG_INF("set I2C failed when moving the motor\n");
		ret = -1;
	}

	return ret;
}

static inline int setAFInf(unsigned long a_u4Position)
{
	spin_lock(g_pAF_SpinLock);
	g_u4AF_INF = a_u4Position;
	spin_unlock(g_pAF_SpinLock);
	return 0;
}

static inline int setAFMacro(unsigned long a_u4Position)
{
	spin_lock(g_pAF_SpinLock);
	g_u4AF_MACRO = a_u4Position;
	spin_unlock(g_pAF_SpinLock);
	return 0;
}

long DW9714AF_Ioctl(struct file *a_pstFile, unsigned int a_u4Command,
		    unsigned long a_u4Param)
{
	long i4RetValue = 0;

	switch (a_u4Command) {
	case AFIOC_G_MOTORINFO:
		i4RetValue =
			getAFInfo((__user struct stAF_MotorInfo *)(a_u4Param));
		break;

	case AFIOC_T_MOVETO:
		i4RetValue = moveAF(a_u4Param);
		break;

	case AFIOC_T_SETINFPOS:
		i4RetValue = setAFInf(a_u4Param);
		break;

	case AFIOC_T_SETMACROPOS:
		i4RetValue = setAFMacro(a_u4Param);
		break;

	default:
		LOG_INF("No CMD\n");
		i4RetValue = -EPERM;
		break;
	}

	return i4RetValue;
}

int DW9714AF_Release(struct inode *a_pstInode, struct file *a_pstFile)
{
	LOG_INF("Start\n");

	if (*g_pAF_Opened == 2) {
		s4AF_WriteReg(200);
		msleep(20);
		s4AF_WriteReg(100);
		msleep(20);
	}

	if (*g_pAF_Opened) {
		spin_lock(g_pAF_SpinLock);
		*g_pAF_Opened = 0;
		g_s4VcmMode = 1;
		spin_unlock(g_pAF_SpinLock);
	}

	LOG_INF("End\n");

	return 0;
}

int DW9714AF_SetI2Cclient(struct i2c_client *pstAF_I2Cclient,
			  spinlock_t *pAF_SpinLock, int *pAF_Opened)
{
	g_pstAF_I2Cclient = pstAF_I2Cclient;
	g_pAF_SpinLock = pAF_SpinLock;
	g_pAF_Opened = pAF_Opened;
	g_s4VcmMode = 1;

	return 1;
}

int DW9714AF_GetFileName(unsigned char *pFileName)
{
	#if SUPPORT_GETTING_LENS_FOLDER_NAME
	char FilePath[256];
	char *FileString;

	sprintf(FilePath, "%s", __FILE__);
	FileString = strrchr(FilePath, '/');
	*FileString = '\0';
	FileString = (strrchr(FilePath, '/') + 1);
	strncpy(pFileName, FileString, AF_MOTOR_NAME);
	LOG_INF("FileName : %s\n", pFileName);
	#else
	pFileName[0] = '\0';
	#endif
	return 1;
}
