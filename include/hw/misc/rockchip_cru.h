/*
 * RK3588 clock and reset routing for modeled peripherals.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_ROCKCHIP_CRU_H
#define HW_MISC_ROCKCHIP_CRU_H

#include "hw/core/qdev-clock.h"

/*
 * Indexed clocks occupy consecutive IDs within each group. A peripheral's
 * primary clock ID also indexes its reset output.
 */
typedef enum RockchipCRUClock {
    ROCKCHIP_CRU_GPIO0,
    ROCKCHIP_CRU_UART0 = ROCKCHIP_CRU_GPIO0 + 5,
    ROCKCHIP_CRU_I2C0 = ROCKCHIP_CRU_UART0 + 10,
    ROCKCHIP_CRU_SPI0 = ROCKCHIP_CRU_I2C0 + 9,
    ROCKCHIP_CRU_PWM0 = ROCKCHIP_CRU_SPI0 + 5,
    ROCKCHIP_CRU_SARADC = ROCKCHIP_CRU_PWM0 + 4,
    ROCKCHIP_CRU_TIMER0,
    ROCKCHIP_CRU_TIMER_BUS0 = ROCKCHIP_CRU_TIMER0 + 12,
    ROCKCHIP_CRU_TIMER_BUS1,
    ROCKCHIP_CRU_WDT,
    ROCKCHIP_CRU_PWM0_OSC,
    ROCKCHIP_CRU_PWM0_BUS = ROCKCHIP_CRU_PWM0_OSC + 4,
    ROCKCHIP_CRU_WDT_BUS = ROCKCHIP_CRU_PWM0_BUS + 4,
    ROCKCHIP_CRU_SARADC_BUS,
    ROCKCHIP_CRU_CLOCK_COUNT,
} RockchipCRUClock;

Clock *rockchip_cru_get_clock(DeviceState *dev, RockchipCRUClock id);

#endif
