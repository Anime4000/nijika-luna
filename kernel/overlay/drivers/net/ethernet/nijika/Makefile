# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
# In this order: the switch starts before its users
obj-$(CONFIG_NIJIKA_NET) += switch.o host.o nic.o
obj-$(CONFIG_NIJIKA_GPON) += gpon.o gpon_fsm.o gpon_hw.o gpon_isr.o gpon_init.o gpon_ploam.o \
	gpon_cam.o i2c.o eeprom.o omci.o bridge.o switch_tbl.o switch_cf.o switch_qos.o ponnet.o l34.o \
	l34_route.o
obj-$(CONFIG_NIJIKA_L34_LAB) += l34_lab.o
