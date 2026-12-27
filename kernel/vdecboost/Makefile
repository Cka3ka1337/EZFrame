# SPDX-License-Identifier: GPL-2.0-only
# make KDIR=<исходники ядра> O=<папка сборки этого ядра> ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
# Ядро должно быть уже собрано: модулю нужны его .config и Module.symvers.
O ?= $(KDIR)

ifneq ($(KERNELRELEASE),)
obj-m := vdecboost.o
# Модулю нужны внутренние заголовки драйвера декодера и часов.
ccflags-y := -I$(srctree)/drivers/media/platform/qcom/venus -I$(srctree)/drivers/clk/qcom
else
all:
	$(MAKE) -C $(KDIR) O=$(O) M=$(CURDIR) modules
clean:
	$(MAKE) -C $(KDIR) O=$(O) M=$(CURDIR) clean
endif
