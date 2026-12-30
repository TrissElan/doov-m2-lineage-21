MTK_PLATFORM := $(subst ",,$(CONFIG_MTK_PLATFORM))

obj-y += axs15260_qhd_dsi_vdo_ips_incell.o

ccflags-y += -I$(srctree)/drivers/misc/mediatek/lcm/inc
ccflags-y += -I$(srctree)/drivers/misc/mediatek/video/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/video/common
ccflags-y += -I$(srctree)/drivers/misc/mediatek/video/$(MTK_PLATFORM)/videox
ccflags-y += -I$(srctree)/drivers/misc/mediatek/video/$(MTK_PLATFORM)/dispsys
ccflags-y += -I$(srctree)/drivers/misc/mediatek/include/mt-plat
