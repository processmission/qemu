/*
 * Rockchip RK3588 IO controller and pin multiplexing
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_RK3588_IOC_H
#define HW_MISC_RK3588_IOC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_RK3588_IOC "rk3588-ioc"
OBJECT_DECLARE_SIMPLE_TYPE(RK3588IOCState, RK3588_IOC)

enum RK3588IOCRegionId {
    RK3588_IOC_PMU1,
    RK3588_IOC_PMU2,
    RK3588_IOC_BUS,
    RK3588_IOC_VCCIO1_4,
    RK3588_IOC_VCCIO3_5,
    RK3588_IOC_VCCIO2,
    RK3588_IOC_VCCIO6,
    RK3588_IOC_EMMC,
    RK3588_IOC_NUM_REGIONS,
};

#define RK3588_IOC_PMU1_BASE    0xfd5f0000
#define RK3588_IOC_PMU2_BASE    0xfd5f4000
#define RK3588_IOC_BUS_BASE     0xfd5f8000
#define RK3588_IOC_VCCIO1_4_BASE 0xfd5f9000
#define RK3588_IOC_VCCIO3_5_BASE 0xfd5fa000
#define RK3588_IOC_VCCIO2_BASE  0xfd5fb000
#define RK3588_IOC_VCCIO6_BASE  0xfd5fc000
#define RK3588_IOC_EMMC_BASE    0xfd5fd000

#define RK3588_IOC_PMU_SIZE     0x4000
#define RK3588_IOC_VCCIO_SIZE   0x1000

#define RK3588_IOC_NUM_GPIO_PINS 160
#define RK3588_IOC_NUM_PWM_PINS  16
#define RK3588_IOC_NUM_UARTS     10
#define RK3588_IOC_NUM_SPIS      4
#define RK3588_IOC_NUM_I2CS      9

void rk3588_ioc_reset_state(DeviceState *dev);

#endif /* HW_MISC_RK3588_IOC_H */
