/*
 * Rockchip RK3588 IO controller and pin multiplexing
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The IOC blocks use the Rockchip HIWORD update convention.  This model
 * implements the four-bit IOMUX selectors for every GPIO pad, including the
 * GPIO0 PMU2-to-BUS secondary selector, and routes the GPIO, PWM, UART, SPI
 * and I2C signals exposed by their QEMU devices.
 */

#include "qemu/osdep.h"
#include "hw/core/irq.h"
#include "hw/misc/rk3588_ioc.h"
#include "hw/misc/rockchip_syscon.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"

#define RK3588_IOC_MAX_WORDS (RK3588_IOC_PMU_SIZE / sizeof(uint32_t))
#define RK3588_IOC_GPIO_FUNC 0
#define RK3588_IOC_SECONDARY_MUX_FUNC 8
#define RK3588_IOC_SPI_CS_PER_CONTROLLER 2
#define RK3588_IOC_GPIO0B5_PDIS_BIT 5
#define RK3588_IOC_LINE_HIGH 1
#define RK3588_IOC_LINE_LOW 0
#define RK3588_IOC_REG_SIZE 4
#define RK3588_IOC_HIWORD_SHIFT 16
#define RK3588_IOC_HIWORD_BITS 16
#define RK3588_IOC_SINGLE_BIT_WIDTH 1

#define RK3588_IOC_PINS_PER_BANK 32
#define RK3588_IOC_PINS_PER_PORT 8
#define RK3588_IOC_IOMUX_FIELD_BITS 4
#define RK3588_IOC_IOMUX_FIELDS_PER_REG 4
#define RK3588_IOC_PULL_FIELD_BITS 2
#define RK3588_IOC_PULL_DOWN 1
#define RK3588_IOC_PULL_UP 3
#define RK3588_IOC_DRIVE_FIELD_BITS 4
#define RK3588_IOC_DRIVE_FIELDS_PER_REG 4
#define RK3588_IOC_DRIVE_WIDTH_2BIT 2
#define RK3588_IOC_DRIVE_WIDTH_3BIT 3
#define RK3588_IOC_DRIVE_RESERVED_CODE_3 3
#define RK3588_IOC_DRIVE_RESERVED_CODE_7 7

#define RK3588_IOC_PMU1_IE_DELTA     0x08
#define RK3588_IOC_PMU1_SMT_DELTA    0x10
#define RK3588_IOC_PMU2_IE_DELTA     0x0c
#define RK3588_IOC_PMU2_SMT_DELTA    0x18
#define RK3588_IOC_VCCIO_IE_DELTA    0x70
#define RK3588_IOC_VCCIO_SMT_DELTA   0x100

#define RK3588_IOC_GPIO0A_IOMUX_L     0x0000
#define RK3588_IOC_GPIO0A_IOMUX_H     0x0004
#define RK3588_IOC_GPIO0B_IOMUX_L     0x0008
#define RK3588_IOC_GPIO0B4_IOMUX_L    0x0000
#define RK3588_IOC_GPIO0C_IOMUX_L     0x0004
#define RK3588_IOC_GPIO0D_IOMUX_L     0x000c
#define RK3588_IOC_PMU2_IOMUX_PORT_STRIDE 0x08
#define RK3588_IOC_GPIO0_BUS_IOMUX_L  0x000c
#define RK3588_IOC_BUS_GPIO1_IOMUX_L  0x0020
#define RK3588_IOC_BUS_IOMUX_BANK_STRIDE 0x20
#define RK3588_IOC_BUS_IOMUX_PORT_STRIDE 0x08
#define RK3588_IOC_BUS_IOMUX_HALF_STRIDE 0x04

#define RK3588_IOC_PMU1_XIN_CON       0x0040
#define RK3588_IOC_XIN_CON_WRITE_MASK 0x000d

#define RK3588_IOC_PMU1_GPIO0A_PDIS  0x0038
#define RK3588_IOC_PMU1_GPIO0B_PDIS  0x003c
#define RK3588_IOC_PMU2_GPIO0B_PDIS  0x004c
#define RK3588_IOC_PMU2_GPIO0C_PDIS  0x0050
#define RK3588_IOC_PMU2_GPIO0D_PDIS  0x0054
#define RK3588_IOC_VCCIO1_4_PDIS     0x0280
#define RK3588_IOC_VCCIO2_PDIS       0x0284
#define RK3588_IOC_VCCIO3_5_PDIS     0x0288
#define RK3588_IOC_VCCIO6_PDIS       0x028c
#define RK3588_IOC_EMMC_PDIS         0x0290

typedef struct RK3588IOCState RK3588IOCState;

typedef struct RK3588IOCRegion {
    RK3588IOCState *ioc;
    MemoryRegion mem;
    enum RK3588IOCRegionId id;
} RK3588IOCRegion;

typedef struct RK3588IOCMuxLocation {
    enum RK3588IOCRegionId region;
    hwaddr offset;
    unsigned int shift;
} RK3588IOCMuxLocation;

typedef struct RK3588IOCInputLocation {
    enum RK3588IOCRegionId region;
    hwaddr offset;
    unsigned int bit;
} RK3588IOCInputLocation;

typedef struct RK3588IOCPwmRoute {
    unsigned int pin;
    enum RK3588IOCRegionId region;
    hwaddr offset;
    unsigned int shift;
    unsigned int function;
    unsigned int pwm;
} RK3588IOCPwmRoute;

typedef enum RK3588IOCSignalType {
    RK3588_IOC_SIGNAL_UART_TX,
    RK3588_IOC_SIGNAL_UART_RX,
    RK3588_IOC_SIGNAL_SPI_SCLK,
    RK3588_IOC_SIGNAL_SPI_MOSI,
    RK3588_IOC_SIGNAL_SPI_MISO,
    RK3588_IOC_SIGNAL_SPI_CS,
    RK3588_IOC_SIGNAL_I2C_SCL,
    RK3588_IOC_SIGNAL_I2C_SDA,
} RK3588IOCSignalType;

typedef struct RK3588IOCSignalRoute {
    unsigned int pin;
    unsigned int function;
    RK3588IOCSignalType type;
    unsigned int index;
    bool from_bus; /* Selected by the BUS_IOC second-level selector. */
} RK3588IOCSignalRoute;

enum RK3588IOCGpioBank {
    RK3588_IOC_GPIO_BANK0,
    RK3588_IOC_GPIO_BANK1,
    RK3588_IOC_GPIO_BANK2,
    RK3588_IOC_GPIO_BANK3,
    RK3588_IOC_GPIO_BANK4,
};

enum RK3588IOCGpioPort {
    RK3588_IOC_GPIO_PORT_A,
    RK3588_IOC_GPIO_PORT_B,
    RK3588_IOC_GPIO_PORT_C,
    RK3588_IOC_GPIO_PORT_D,
};

struct RK3588IOCState {
    SysBusDevice parent_obj;

    RK3588IOCRegion region[RK3588_IOC_NUM_REGIONS];
    uint32_t regs[RK3588_IOC_NUM_REGIONS][RK3588_IOC_MAX_WORDS];

    qemu_irq gpio_in[RK3588_IOC_NUM_GPIO_PINS];
    qemu_irq uart_rx[RK3588_IOC_NUM_UARTS];
    qemu_irq spi_miso[RK3588_IOC_NUM_SPIS];
    qemu_irq pin_out[RK3588_IOC_NUM_GPIO_PINS];
    qemu_irq pin_oe[RK3588_IOC_NUM_GPIO_PINS];

    uint32_t write_mask[RK3588_IOC_NUM_REGIONS][RK3588_IOC_MAX_WORDS];
    uint32_t gpio_level[RK3588_IOC_NUM_GPIO_PINS];
    uint32_t gpio_oe[RK3588_IOC_NUM_GPIO_PINS];
    uint32_t uart_tx_level[RK3588_IOC_NUM_UARTS];
    uint32_t spi_sclk_level[RK3588_IOC_NUM_SPIS];
    uint32_t spi_mosi_level[RK3588_IOC_NUM_SPIS];
    uint32_t spi_cs_level[RK3588_IOC_NUM_SPIS *
                         RK3588_IOC_SPI_CS_PER_CONTROLLER];
    uint32_t i2c_scl_low[RK3588_IOC_NUM_I2CS];
    uint32_t i2c_sda_low[RK3588_IOC_NUM_I2CS];
    uint32_t pwm_level[RK3588_IOC_NUM_PWM_PINS];
    uint32_t pin_oe_level[RK3588_IOC_NUM_GPIO_PINS];

    /* External pad inputs are outside the SoC reset domain. */
    uint32_t pin_level[RK3588_IOC_NUM_GPIO_PINS];
    bool pin_driven[RK3588_IOC_NUM_GPIO_PINS];
};

typedef struct RK3588IOCResetValue {
    enum RK3588IOCRegionId region;
    hwaddr offset;
    uint32_t value;
} RK3588IOCResetValue;

typedef struct RK3588IOCPinRange {
    uint8_t start_pin;
    enum RK3588IOCRegionId region;
    uint16_t offset;
} RK3588IOCPinRange;

typedef struct RK3588IOCElectricalRange {
    uint8_t start_pin;
    enum RK3588IOCRegionId region;
    uint16_t pull_offset;
    uint16_t ie_delta;
    uint16_t smt_delta;
} RK3588IOCElectricalRange;

typedef struct RK3588IOCDriveWidthRange {
    uint8_t start_pin;
    uint8_t end_pin;
    uint8_t width;
} RK3588IOCDriveWidthRange;

typedef struct RK3588IOCPdisRange {
    uint8_t start_pin;
    uint8_t end_pin;
    enum RK3588IOCRegionId region;
    uint16_t offset;
    uint8_t first_bit;
    bool per_pin;
} RK3588IOCPdisRange;

enum RK3588IOCPinIndex {
    RK3588_IOC_GPIO0_A0 = 0,
    RK3588_IOC_GPIO0_B0 = 8,
    RK3588_IOC_GPIO0_B4 = 12,
    RK3588_IOC_GPIO0_B5 = 13,
    RK3588_IOC_GPIO0_C0 = 16,
    RK3588_IOC_GPIO0_C4 = 20,
    RK3588_IOC_GPIO0_D0 = 24,
    RK3588_IOC_GPIO0_D5 = 29,
    RK3588_IOC_GPIO1_A0 = 32,
    RK3588_IOC_GPIO1_B0 = 40,
    RK3588_IOC_GPIO1_C0 = 48,
    RK3588_IOC_GPIO1_D0 = 56,
    RK3588_IOC_GPIO1_D6 = 62,
    RK3588_IOC_GPIO2_A0 = 64,
    RK3588_IOC_GPIO2_A4 = 68,
    RK3588_IOC_GPIO2_A6 = 70,
    RK3588_IOC_GPIO2_B0 = 72,
    RK3588_IOC_GPIO2_C0 = 80,
    RK3588_IOC_GPIO2_D0 = 88,
    RK3588_IOC_GPIO3_A0 = 96,
    RK3588_IOC_GPIO3_B0 = 104,
    RK3588_IOC_GPIO3_C0 = 112,
    RK3588_IOC_GPIO3_D0 = 120,
    RK3588_IOC_GPIO4_A0 = 128,
    RK3588_IOC_GPIO4_B0 = 136,
    RK3588_IOC_GPIO4_C0 = 144,
    RK3588_IOC_GPIO4_C2 = 146,
    RK3588_IOC_GPIO4_C7 = 151,
    RK3588_IOC_GPIO4_D0 = 152,
    RK3588_IOC_PIN_COUNT = 160,
};

static const uint32_t rk3588_ioc_region_sizes[RK3588_IOC_NUM_REGIONS] = {
    [RK3588_IOC_PMU1] = RK3588_IOC_PMU_SIZE,
    [RK3588_IOC_PMU2] = RK3588_IOC_PMU_SIZE,
    [RK3588_IOC_BUS] = RK3588_IOC_VCCIO_SIZE,
    [RK3588_IOC_VCCIO1_4] = RK3588_IOC_VCCIO_SIZE,
    [RK3588_IOC_VCCIO3_5] = RK3588_IOC_VCCIO_SIZE,
    [RK3588_IOC_VCCIO2] = RK3588_IOC_VCCIO_SIZE,
    [RK3588_IOC_VCCIO6] = RK3588_IOC_VCCIO_SIZE,
    [RK3588_IOC_EMMC] = RK3588_IOC_VCCIO_SIZE,
};

static bool rk3588_ioc_pad_is_valid(unsigned int pin)
{
    /*
     * TRM GPIO indexes that do not expose a bonded pad or IOC electrical
     * fields.  They therefore have no IOMUX, pull, drive, IE, or SMT bits.
     */
    static const uint8_t reserved_pads[] = {
        12, 31, 68, 69, 86, 87, 126, 127, 151, 158, 159,
    };

    if (pin >= RK3588_IOC_NUM_GPIO_PINS) {
        return false;
    }

    for (unsigned int i = 0; i < ARRAY_SIZE(reserved_pads); i++) {
        if (pin == reserved_pads[i]) {
            return false;
        }
    }

    return true;
}

static unsigned int rk3588_ioc_pin_bank(unsigned int pin)
{
    return pin / RK3588_IOC_PINS_PER_BANK;
}

static unsigned int rk3588_ioc_pin_index(unsigned int pin)
{
    return pin % RK3588_IOC_PINS_PER_BANK;
}

static unsigned int rk3588_ioc_pin_port(unsigned int pin)
{
    return rk3588_ioc_pin_index(pin) / RK3588_IOC_PINS_PER_PORT;
}

static unsigned int rk3588_ioc_pin_bit(unsigned int pin)
{
    return rk3588_ioc_pin_index(pin) % RK3588_IOC_PINS_PER_PORT;
}

static unsigned int rk3588_ioc_iomux_shift(unsigned int pin)
{
    return (rk3588_ioc_pin_bit(pin) % RK3588_IOC_IOMUX_FIELDS_PER_REG) *
           RK3588_IOC_IOMUX_FIELD_BITS;
}

static unsigned int rk3588_ioc_pull_shift(unsigned int pin)
{
    return rk3588_ioc_pin_bit(pin) * RK3588_IOC_PULL_FIELD_BITS;
}

static unsigned int rk3588_ioc_drive_shift(unsigned int pin)
{
    return (pin % RK3588_IOC_DRIVE_FIELDS_PER_REG) *
           RK3588_IOC_DRIVE_FIELD_BITS;
}

static uint32_t rk3588_ioc_field_mask(unsigned int shift, unsigned int width)
{
    return MAKE_64BIT_MASK(shift, width);
}

/*
 * PWM routes documented by the RK3588 TRM and exposed on the ROCK 5B
 * 40-pin header or the on-board fan.  Pin numbers are SoC GPIO numbers:
 * bank * 32 + port * 8 + index.
 */
static const RK3588IOCPwmRoute rk3588_ioc_pwm_routes[] = {
    { 9, RK3588_IOC_PMU1, 0x08, 4, 0x3, 5 },   /* GPIO0_B1/PWM5_M0 */
    { 15, RK3588_IOC_PMU2, 0x00, 12, 0x3, 0 }, /* GPIO0_B7/PWM0_M0 */
    { 16, RK3588_IOC_PMU2, 0x04, 0, 0x3, 1 },  /* GPIO0_C0/PWM1_M0 */
    { 20, RK3588_IOC_PMU2, 0x08, 0, 0x3, 2 },  /* GPIO0_C4/PWM2_M0 */
    { 34, RK3588_IOC_BUS, 0x20, 8, 0xb, 0 },   /* GPIO1_A2/PWM0_M2 */
    { 35, RK3588_IOC_BUS, 0x20, 12, 0xb, 1 },  /* GPIO1_A3/PWM1_M2 */
    { 47, RK3588_IOC_BUS, 0x2c, 12, 0xb, 13 }, /* GPIO1_B7/PWM13_M2 */
    { 63, RK3588_IOC_BUS, 0x3c, 12, 0xb, 15 }, /* GPIO1_D7/PWM15_IR_M3 */
    { 103, RK3588_IOC_BUS, 0x64, 12, 0xb, 8 }, /* GPIO3_A7/PWM8_M0 */
    { 105, RK3588_IOC_BUS, 0x68, 4, 0xb, 2 },  /* GPIO3_B1/PWM2_M1 */
    { 106, RK3588_IOC_BUS, 0x68, 8, 0xb, 3 },  /* GPIO3_B2/PWM3_IR_M1 */
    { 109, RK3588_IOC_BUS, 0x6c, 4, 0xb, 12 }, /* GPIO3_B5/PWM12_M0 */
    { 110, RK3588_IOC_BUS, 0x6c, 8, 0xb, 13 }, /* GPIO3_B6/PWM13_M0 */
    { 114, RK3588_IOC_BUS, 0x70, 8, 0xb, 14 }, /* GPIO3_C2/PWM14_M0 */
    { 115, RK3588_IOC_BUS, 0x70, 12, 0xb, 15 },/* GPIO3_C3/PWM15_IR_M0 */
    { 138, RK3588_IOC_BUS, 0x88, 8, 0xb, 14 }, /* GPIO4_B2/PWM14_M1 */
    { 139, RK3588_IOC_BUS, 0x88, 12, 0xb, 15 },/* GPIO4_B3/PWM15_IR_M1 */
    { 148, RK3588_IOC_BUS, 0x94, 0, 0xb, 5 },  /* GPIO4_C4/PWM5_M2 */
    { 149, RK3588_IOC_BUS, 0x94, 4, 0xb, 6 },  /* GPIO4_C5/PWM6_M2 */
    { 150, RK3588_IOC_BUS, 0x94, 8, 0xb, 7 },  /* GPIO4_C6/PWM7_IR_M3 */
};

static const RK3588IOCSignalRoute rk3588_ioc_signal_routes[] = {
    /* GPIO0 alternate functions are selected through PMU primary value 8. */
    { 13, 10, RK3588_IOC_SIGNAL_UART_TX, 2, true },
    { 14, 10, RK3588_IOC_SIGNAL_UART_RX, 2, true },
    { 42, 10, RK3588_IOC_SIGNAL_UART_RX, 4, false },
    { 43, 10, RK3588_IOC_SIGNAL_UART_TX, 4, false },
    { 105, 10, RK3588_IOC_SIGNAL_UART_TX, 2, false },
    { 106, 10, RK3588_IOC_SIGNAL_UART_RX, 2, false },
    { 109, 10, RK3588_IOC_SIGNAL_UART_TX, 3, false },
    { 110, 10, RK3588_IOC_SIGNAL_UART_RX, 3, false },
    { 112, 10, RK3588_IOC_SIGNAL_UART_TX, 7, false },
    { 113, 10, RK3588_IOC_SIGNAL_UART_RX, 7, false },

    { 149, 9, RK3588_IOC_SIGNAL_I2C_SCL, 0, false },
    { 150, 9, RK3588_IOC_SIGNAL_I2C_SDA, 0, false },
    { 13, 9, RK3588_IOC_SIGNAL_I2C_SCL, 1, true },
    { 14, 9, RK3588_IOC_SIGNAL_I2C_SDA, 1, true },
    { 111, 9, RK3588_IOC_SIGNAL_I2C_SCL, 3, false },
    { 112, 9, RK3588_IOC_SIGNAL_I2C_SDA, 3, false },
    { 138, 9, RK3588_IOC_SIGNAL_I2C_SCL, 7, false },
    { 139, 9, RK3588_IOC_SIGNAL_I2C_SDA, 7, false },
    { 114, 9, RK3588_IOC_SIGNAL_I2C_SCL, 8, false },
    { 115, 9, RK3588_IOC_SIGNAL_I2C_SDA, 8, false },

    { 41, 8, RK3588_IOC_SIGNAL_SPI_MISO, 0, false },
    { 42, 8, RK3588_IOC_SIGNAL_SPI_MOSI, 0, false },
    { 43, 8, RK3588_IOC_SIGNAL_SPI_SCLK, 0, false },
    { 44, 8, RK3588_IOC_SIGNAL_SPI_CS, 0, false },
    { 45, 8, RK3588_IOC_SIGNAL_SPI_CS, 1, false },

    { 111, 8, RK3588_IOC_SIGNAL_SPI_MOSI, 1, false },
    { 112, 8, RK3588_IOC_SIGNAL_SPI_MISO, 1, false },
    { 113, 8, RK3588_IOC_SIGNAL_SPI_SCLK, 1, false },
    { 114, 8, RK3588_IOC_SIGNAL_SPI_CS, 2, false },
    { 115, 8, RK3588_IOC_SIGNAL_SPI_CS, 3, false },

    { 146, 8, RK3588_IOC_SIGNAL_SPI_CS, 6, false },
    { 147, 8, RK3588_IOC_SIGNAL_SPI_CS, 7, false },
    { 148, 8, RK3588_IOC_SIGNAL_SPI_MISO, 3, false },
    { 149, 8, RK3588_IOC_SIGNAL_SPI_MOSI, 3, false },
    { 150, 8, RK3588_IOC_SIGNAL_SPI_SCLK, 3, false },
};

/*
 * Reset values from the RK3588 TRM V1.0 IOC register summaries.  Other
 * registers reset to zero until their individual fields are modeled.
 */
static const RK3588IOCResetValue rk3588_ioc_resets[] = {
    { RK3588_IOC_PMU1, 0x0000, 0x00000020 },
    { RK3588_IOC_PMU1, 0x0010, 0x00001111 },
    { RK3588_IOC_PMU1, 0x0014, 0x00001111 },
    { RK3588_IOC_PMU1, 0x0018, 0x00001111 },
    { RK3588_IOC_PMU1, 0x0020, 0x0000c751 },
    { RK3588_IOC_PMU1, 0x0024, 0x00000030 },
    { RK3588_IOC_PMU1, 0x0028, 0x000000ff },
    { RK3588_IOC_PMU1, 0x002c, 0x0000000f },
    { RK3588_IOC_PMU1, 0x0040, 0x00000008 },
    { RK3588_IOC_PMU2, 0x0014, 0x00006660 },
    { RK3588_IOC_PMU2, 0x0018, 0x00006666 },
    { RK3588_IOC_PMU2, 0x001c, 0x00006666 },
    { RK3588_IOC_PMU2, 0x0020, 0x00006666 },
    { RK3588_IOC_PMU2, 0x0024, 0x00000666 },
    { RK3588_IOC_PMU2, 0x0028, 0x00005400 },
    { RK3588_IOC_PMU2, 0x002c, 0x00007d55 },
    { RK3588_IOC_PMU2, 0x0030, 0x00001ffd },
    { RK3588_IOC_PMU2, 0x0034, 0x000000e0 },
    { RK3588_IOC_PMU2, 0x0038, 0x000000ff },
    { RK3588_IOC_PMU2, 0x003c, 0x0000007f },
    { RK3588_IOC_BUS, 0x0098, 0x00005500 },
    { RK3588_IOC_VCCIO1_4, 0x0180, 0x000000ff },
    { RK3588_IOC_VCCIO1_4, 0x0184, 0x000000ff },
    { RK3588_IOC_VCCIO1_4, 0x0188, 0x000000ff },
    { RK3588_IOC_VCCIO1_4, 0x018c, 0x000000ff },
    { RK3588_IOC_VCCIO1_4, 0x0020, 0x00006666 },
    { RK3588_IOC_VCCIO1_4, 0x0024, 0x00006666 },
    { RK3588_IOC_VCCIO1_4, 0x0028, 0x00006666 },
    { RK3588_IOC_VCCIO1_4, 0x002c, 0x00006666 },
    { RK3588_IOC_VCCIO1_4, 0x0030, 0x00001111 },
    { RK3588_IOC_VCCIO1_4, 0x0034, 0x00001111 },
    { RK3588_IOC_VCCIO1_4, 0x0038, 0x00001111 },
    { RK3588_IOC_VCCIO1_4, 0x003c, 0x00006611 },
    { RK3588_IOC_VCCIO1_4, 0x0110, 0x0000d555 },
    { RK3588_IOC_VCCIO1_4, 0x0114, 0x0000ff57 },
    { RK3588_IOC_VCCIO1_4, 0x0118, 0x00005550 },
    { RK3588_IOC_VCCIO1_4, 0x011c, 0x0000f555 },
    { RK3588_IOC_VCCIO3_5, 0x0044, 0x00001100 },
    { RK3588_IOC_VCCIO3_5, 0x0048, 0x00001111 },
    { RK3588_IOC_VCCIO3_5, 0x004c, 0x00001111 },
    { RK3588_IOC_VCCIO3_5, 0x0050, 0x00001111 },
    { RK3588_IOC_VCCIO3_5, 0x0054, 0x00000011 },
    { RK3588_IOC_VCCIO3_5, 0x0060, 0x00006666 },
    { RK3588_IOC_VCCIO3_5, 0x0064, 0x00006666 },
    { RK3588_IOC_VCCIO3_5, 0x0068, 0x00006666 },
    { RK3588_IOC_VCCIO3_5, 0x006c, 0x00006666 },
    { RK3588_IOC_VCCIO3_5, 0x0070, 0x00006666 },
    { RK3588_IOC_VCCIO3_5, 0x0074, 0x00006666 },
    { RK3588_IOC_VCCIO3_5, 0x0078, 0x00006666 },
    { RK3588_IOC_VCCIO3_5, 0x007c, 0x00000066 },
    { RK3588_IOC_VCCIO3_5, 0x0090, 0x00001100 },
    { RK3588_IOC_VCCIO3_5, 0x0094, 0x00000111 },
    { RK3588_IOC_VCCIO3_5, 0x0120, 0x0000f000 },
    { RK3588_IOC_VCCIO3_5, 0x0124, 0x00005f7f },
    { RK3588_IOC_VCCIO3_5, 0x0128, 0x00000555 },
    { RK3588_IOC_VCCIO3_5, 0x0130, 0x0000d5ff },
    { RK3588_IOC_VCCIO3_5, 0x0134, 0x00005fd7 },
    { RK3588_IOC_VCCIO3_5, 0x0138, 0x0000ff55 },
    { RK3588_IOC_VCCIO3_5, 0x013c, 0x00000557 },
    { RK3588_IOC_VCCIO3_5, 0x0148, 0x00001550 },
    { RK3588_IOC_VCCIO3_5, 0x0190, 0x000000c0 },
    { RK3588_IOC_VCCIO3_5, 0x0194, 0x000000ff },
    { RK3588_IOC_VCCIO3_5, 0x0198, 0x0000003f },
    { RK3588_IOC_VCCIO3_5, 0x01a0, 0x000000ff },
    { RK3588_IOC_VCCIO3_5, 0x01a4, 0x000000ff },
    { RK3588_IOC_VCCIO3_5, 0x01a8, 0x000000ff },
    { RK3588_IOC_VCCIO3_5, 0x01ac, 0x0000003f },
    { RK3588_IOC_VCCIO3_5, 0x01b8, 0x0000007c },
    { RK3588_IOC_VCCIO6, 0x01b0, 0x000000ff },
    { RK3588_IOC_VCCIO6, 0x01b4, 0x000000ff },
    { RK3588_IOC_VCCIO6, 0x01b8, 0x00000003 },
    { RK3588_IOC_VCCIO6, 0x0080, 0x00006666 },
    { RK3588_IOC_VCCIO6, 0x0084, 0x00006666 },
    { RK3588_IOC_VCCIO6, 0x0088, 0x00006666 },
    { RK3588_IOC_VCCIO6, 0x008c, 0x00006666 },
    { RK3588_IOC_VCCIO6, 0x0090, 0x00000066 },
    { RK3588_IOC_VCCIO6, 0x0140, 0x00005555 },
    { RK3588_IOC_VCCIO6, 0x0144, 0x0000d7fd },
    { RK3588_IOC_VCCIO6, 0x0148, 0x00000007 },
    { RK3588_IOC_VCCIO2, 0x0098, 0x00006666 },
    { RK3588_IOC_VCCIO2, 0x009c, 0x00000066 },
    { RK3588_IOC_VCCIO2, 0x014c, 0x000007ff },
    { RK3588_IOC_VCCIO2, 0x01bc, 0x0000003f },
    { RK3588_IOC_EMMC, 0x0040, 0x00006666 },
    { RK3588_IOC_EMMC, 0x0058, 0x00006666 },
    { RK3588_IOC_EMMC, 0x005c, 0x00006666 },
    { RK3588_IOC_EMMC, 0x0120, 0x00000057 },
    { RK3588_IOC_EMMC, 0x012c, 0x0000ffff },
    { RK3588_IOC_EMMC, 0x0190, 0x0000000f },
    { RK3588_IOC_EMMC, 0x019c, 0x000000ff },
};

/*
 * Pull, input-enable and Schmitt registers share the same pin grouping.
 * IE and SMT offsets are expressed relative to the pull register so each pin
 * range has one authoritative location.
 */
static const RK3588IOCElectricalRange rk3588_ioc_electrical_ranges[] = {
    { RK3588_IOC_GPIO0_A0, RK3588_IOC_PMU1, 0x0020,
      RK3588_IOC_PMU1_IE_DELTA, RK3588_IOC_PMU1_SMT_DELTA },
    { RK3588_IOC_GPIO0_B0, RK3588_IOC_PMU1, 0x0024,
      RK3588_IOC_PMU1_IE_DELTA, RK3588_IOC_PMU1_SMT_DELTA },
    { RK3588_IOC_GPIO0_B5, RK3588_IOC_PMU2, 0x0028,
      RK3588_IOC_PMU2_IE_DELTA, RK3588_IOC_PMU2_SMT_DELTA },
    { RK3588_IOC_GPIO0_C0, RK3588_IOC_PMU2, 0x002c,
      RK3588_IOC_PMU2_IE_DELTA, RK3588_IOC_PMU2_SMT_DELTA },
    { RK3588_IOC_GPIO0_D0, RK3588_IOC_PMU2, 0x0030,
      RK3588_IOC_PMU2_IE_DELTA, RK3588_IOC_PMU2_SMT_DELTA },
    { RK3588_IOC_GPIO1_A0, RK3588_IOC_VCCIO1_4, 0x0110,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO1_B0, RK3588_IOC_VCCIO1_4, 0x0114,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO1_C0, RK3588_IOC_VCCIO1_4, 0x0118,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO1_D0, RK3588_IOC_VCCIO1_4, 0x011c,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO2_A0, RK3588_IOC_EMMC, 0x0120,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO2_A6, RK3588_IOC_VCCIO3_5, 0x0120,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO2_B0, RK3588_IOC_VCCIO3_5, 0x0124,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO2_C0, RK3588_IOC_VCCIO3_5, 0x0128,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO2_D0, RK3588_IOC_EMMC, 0x012c,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO3_A0, RK3588_IOC_VCCIO3_5, 0x0130,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO3_B0, RK3588_IOC_VCCIO3_5, 0x0134,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO3_C0, RK3588_IOC_VCCIO3_5, 0x0138,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO3_D0, RK3588_IOC_VCCIO3_5, 0x013c,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO4_A0, RK3588_IOC_VCCIO6, 0x0140,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO4_B0, RK3588_IOC_VCCIO6, 0x0144,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO4_C0, RK3588_IOC_VCCIO6, 0x0148,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO4_C2, RK3588_IOC_VCCIO3_5, 0x0148,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
    { RK3588_IOC_GPIO4_D0, RK3588_IOC_VCCIO2, 0x014c,
      RK3588_IOC_VCCIO_IE_DELTA, RK3588_IOC_VCCIO_SMT_DELTA },
};

static const RK3588IOCPinRange rk3588_ioc_drive_ranges[] = {
    { 0, RK3588_IOC_PMU1, 0x0010 },
    { 4, RK3588_IOC_PMU1, 0x0014 },
    { 8, RK3588_IOC_PMU1, 0x0018 },
    { 12, RK3588_IOC_PMU2, 0x0014 },
    { 16, RK3588_IOC_PMU2, 0x0018 },
    { 20, RK3588_IOC_PMU2, 0x001c },
    { 24, RK3588_IOC_PMU2, 0x0020 },
    { 28, RK3588_IOC_PMU2, 0x0024 },
    { 32, RK3588_IOC_VCCIO1_4, 0x0020 },
    { 36, RK3588_IOC_VCCIO1_4, 0x0024 },
    { 40, RK3588_IOC_VCCIO1_4, 0x0028 },
    { 44, RK3588_IOC_VCCIO1_4, 0x002c },
    { 48, RK3588_IOC_VCCIO1_4, 0x0030 },
    { 52, RK3588_IOC_VCCIO1_4, 0x0034 },
    { 56, RK3588_IOC_VCCIO1_4, 0x0038 },
    { 60, RK3588_IOC_VCCIO1_4, 0x003c },
    { 64, RK3588_IOC_EMMC, 0x0040 },
    { 68, RK3588_IOC_VCCIO3_5, 0x0044 },
    { 72, RK3588_IOC_VCCIO3_5, 0x0048 },
    { 76, RK3588_IOC_VCCIO3_5, 0x004c },
    { 80, RK3588_IOC_VCCIO3_5, 0x0050 },
    { 84, RK3588_IOC_VCCIO3_5, 0x0054 },
    { 88, RK3588_IOC_EMMC, 0x0058 },
    { 92, RK3588_IOC_EMMC, 0x005c },
    { 96, RK3588_IOC_VCCIO3_5, 0x0060 },
    { 100, RK3588_IOC_VCCIO3_5, 0x0064 },
    { 104, RK3588_IOC_VCCIO3_5, 0x0068 },
    { 108, RK3588_IOC_VCCIO3_5, 0x006c },
    { 112, RK3588_IOC_VCCIO3_5, 0x0070 },
    { 116, RK3588_IOC_VCCIO3_5, 0x0074 },
    { 120, RK3588_IOC_VCCIO3_5, 0x0078 },
    { 124, RK3588_IOC_VCCIO3_5, 0x007c },
    { 128, RK3588_IOC_VCCIO6, 0x0080 },
    { 132, RK3588_IOC_VCCIO6, 0x0084 },
    { 136, RK3588_IOC_VCCIO6, 0x0088 },
    { 140, RK3588_IOC_VCCIO6, 0x008c },
    { 144, RK3588_IOC_VCCIO6, 0x0090 },
    { 146, RK3588_IOC_VCCIO3_5, 0x0090 },
    { 148, RK3588_IOC_VCCIO3_5, 0x0094 },
    { 152, RK3588_IOC_VCCIO2, 0x0098 },
    { 156, RK3588_IOC_VCCIO2, 0x009c },
};

/*
 * Drive registers have four fields, but adjacent register groups can use
 * different field widths.  These are the ranges that use the narrower field.
 */
static const RK3588IOCDriveWidthRange rk3588_ioc_drive_width_ranges[] = {
    { RK3588_IOC_GPIO0_A0, RK3588_IOC_GPIO0_B4,
      RK3588_IOC_DRIVE_WIDTH_2BIT },
    { RK3588_IOC_GPIO1_C0, RK3588_IOC_GPIO1_D6,
      RK3588_IOC_DRIVE_WIDTH_2BIT },
    { RK3588_IOC_GPIO2_A6, RK3588_IOC_GPIO2_D0,
      RK3588_IOC_DRIVE_WIDTH_2BIT },
    { RK3588_IOC_GPIO4_C2, RK3588_IOC_GPIO4_C7,
      RK3588_IOC_DRIVE_WIDTH_2BIT },
};

/*
 * PMU PDIS fields are per-pin; VCCIO and eMMC PDIS fields cover a whole
 * supply domain.  first_bit is either the first pin's bit or the shared bit.
 */
static const RK3588IOCPdisRange rk3588_ioc_pdis_ranges[] = {
    { RK3588_IOC_GPIO0_A0, RK3588_IOC_GPIO0_B0, RK3588_IOC_PMU1,
      RK3588_IOC_PMU1_GPIO0A_PDIS, 0, true },
    { RK3588_IOC_GPIO0_B0, RK3588_IOC_GPIO0_B4, RK3588_IOC_PMU1,
      RK3588_IOC_PMU1_GPIO0B_PDIS, 0, true },
    { RK3588_IOC_GPIO0_B5, RK3588_IOC_GPIO0_C0, RK3588_IOC_PMU2,
      RK3588_IOC_PMU2_GPIO0B_PDIS, RK3588_IOC_GPIO0B5_PDIS_BIT, true },
    { RK3588_IOC_GPIO0_C0, RK3588_IOC_GPIO0_D0, RK3588_IOC_PMU2,
      RK3588_IOC_PMU2_GPIO0C_PDIS, 0, true },
    { RK3588_IOC_GPIO0_D0, RK3588_IOC_GPIO1_A0, RK3588_IOC_PMU2,
      RK3588_IOC_PMU2_GPIO0D_PDIS, 0, true },
    { RK3588_IOC_GPIO1_A0, RK3588_IOC_GPIO1_C0, RK3588_IOC_VCCIO1_4,
      RK3588_IOC_VCCIO1_4_PDIS, 1, false },
    { RK3588_IOC_GPIO1_C0, RK3588_IOC_GPIO2_A0, RK3588_IOC_VCCIO1_4,
      RK3588_IOC_VCCIO1_4_PDIS, 0, false },
    { RK3588_IOC_GPIO2_A0, RK3588_IOC_GPIO2_A4, RK3588_IOC_EMMC,
      RK3588_IOC_EMMC_PDIS, 0, false },
    { RK3588_IOC_GPIO2_A4, RK3588_IOC_GPIO2_D0, RK3588_IOC_VCCIO3_5,
      RK3588_IOC_VCCIO3_5_PDIS, 0, false },
    { RK3588_IOC_GPIO2_D0, RK3588_IOC_GPIO3_A0, RK3588_IOC_EMMC,
      RK3588_IOC_EMMC_PDIS, 0, false },
    { RK3588_IOC_GPIO3_A0, RK3588_IOC_GPIO4_A0, RK3588_IOC_VCCIO3_5,
      RK3588_IOC_VCCIO3_5_PDIS, 1, false },
    { RK3588_IOC_GPIO4_A0, RK3588_IOC_GPIO4_C2, RK3588_IOC_VCCIO6,
      RK3588_IOC_VCCIO6_PDIS, 0, false },
    { RK3588_IOC_GPIO4_C2, RK3588_IOC_GPIO4_D0, RK3588_IOC_VCCIO3_5,
      RK3588_IOC_VCCIO3_5_PDIS, 0, false },
    { RK3588_IOC_GPIO4_D0, RK3588_IOC_PIN_COUNT, RK3588_IOC_VCCIO2,
      RK3588_IOC_VCCIO2_PDIS, 0, false },
};

static bool rk3588_ioc_gpio_mux_location(unsigned int pin,
                                         RK3588IOCMuxLocation *loc)
{
    unsigned int bank = rk3588_ioc_pin_bank(pin);
    unsigned int port = rk3588_ioc_pin_port(pin);
    unsigned int bit = rk3588_ioc_pin_bit(pin);

    if (!rk3588_ioc_pad_is_valid(pin)) {
        return false;
    }

    loc->shift = rk3588_ioc_iomux_shift(pin);
    switch (bank) {
    case RK3588_IOC_GPIO_BANK0:
        if (port == RK3588_IOC_GPIO_PORT_A) {
            loc->region = RK3588_IOC_PMU1;
            loc->offset = bit < RK3588_IOC_IOMUX_FIELDS_PER_REG ?
                          RK3588_IOC_GPIO0A_IOMUX_L :
                          RK3588_IOC_GPIO0A_IOMUX_H;
        } else if (port == RK3588_IOC_GPIO_PORT_B &&
                   bit < RK3588_IOC_IOMUX_FIELDS_PER_REG) {
            loc->region = RK3588_IOC_PMU1;
            loc->offset = RK3588_IOC_GPIO0B_IOMUX_L;
        } else if (port == RK3588_IOC_GPIO_PORT_B) {
            loc->region = RK3588_IOC_PMU2;
            loc->offset = RK3588_IOC_GPIO0B4_IOMUX_L;
        } else {
            loc->region = RK3588_IOC_PMU2;
            loc->offset = RK3588_IOC_GPIO0C_IOMUX_L +
                          (port - RK3588_IOC_GPIO_PORT_C) *
                          RK3588_IOC_PMU2_IOMUX_PORT_STRIDE +
                          (bit >= RK3588_IOC_IOMUX_FIELDS_PER_REG ?
                           RK3588_IOC_BUS_IOMUX_HALF_STRIDE : 0);
        }
        return true;
    case RK3588_IOC_GPIO_BANK1:
    case RK3588_IOC_GPIO_BANK2:
    case RK3588_IOC_GPIO_BANK3:
    case RK3588_IOC_GPIO_BANK4:
        loc->region = RK3588_IOC_BUS;
        loc->offset = RK3588_IOC_BUS_GPIO1_IOMUX_L +
                      (bank - RK3588_IOC_GPIO_BANK1) *
                      RK3588_IOC_BUS_IOMUX_BANK_STRIDE +
                      port * RK3588_IOC_BUS_IOMUX_PORT_STRIDE +
                      (bit >= RK3588_IOC_IOMUX_FIELDS_PER_REG ?
                       RK3588_IOC_BUS_IOMUX_HALF_STRIDE : 0);
        return true;
    default:
        return false;
    }
}

static bool rk3588_ioc_gpio_bus_mux_location(unsigned int pin,
                                              RK3588IOCMuxLocation *loc)
{
    unsigned int bank = rk3588_ioc_pin_bank(pin);
    unsigned int local = rk3588_ioc_pin_index(pin);

    if (!rk3588_ioc_pad_is_valid(pin) ||
        bank != RK3588_IOC_GPIO_BANK0 ||
        !((local >= RK3588_IOC_GPIO0_B5 && local <= RK3588_IOC_GPIO0_C0) ||
          (local >= RK3588_IOC_GPIO0_C4 &&
           local <= RK3588_IOC_GPIO0_D5))) {
        return false;
    }

    loc->region = RK3588_IOC_BUS;
    loc->offset = RK3588_IOC_GPIO0_BUS_IOMUX_L +
                  ((local - RK3588_IOC_GPIO0_B5 + 1) /
                   RK3588_IOC_IOMUX_FIELDS_PER_REG) *
                  RK3588_IOC_BUS_IOMUX_HALF_STRIDE;
    loc->shift = rk3588_ioc_iomux_shift(pin);
    return true;
}

static uint32_t rk3588_ioc_get_mux(RK3588IOCState *s, unsigned int pin,
                                   bool *from_bus)
{
    RK3588IOCMuxLocation loc;
    uint32_t mux;

    if (from_bus) {
        *from_bus = false;
    }
    if (!rk3588_ioc_gpio_mux_location(pin, &loc)) {
        return 0;
    }

    mux = extract32(s->regs[loc.region][loc.offset / sizeof(uint32_t)],
                    loc.shift, RK3588_IOC_IOMUX_FIELD_BITS);
    if (mux == RK3588_IOC_SECONDARY_MUX_FUNC &&
        rk3588_ioc_gpio_bus_mux_location(pin, &loc)) {
        if (from_bus) {
            *from_bus = true;
        }
        mux = extract32(s->regs[loc.region][loc.offset / sizeof(uint32_t)],
                        loc.shift, RK3588_IOC_IOMUX_FIELD_BITS);
    }

    return mux;
}

static bool rk3588_ioc_mux_matches(RK3588IOCState *s, unsigned int pin,
                                   unsigned int function, bool from_bus)
{
    bool selected_from_bus;

    return rk3588_ioc_get_mux(s, pin, &selected_from_bus) == function &&
           selected_from_bus == from_bus;
}

static bool rk3588_ioc_is_gpio(RK3588IOCState *s, unsigned int pin)
{
    return rk3588_ioc_mux_matches(s, pin, RK3588_IOC_GPIO_FUNC, false);
}

static const RK3588IOCPinRange *rk3588_ioc_find_range(
    const RK3588IOCPinRange *ranges, size_t count, unsigned int pin)
{
    for (size_t i = count; i > 0; i--) {
        if (pin >= ranges[i - 1].start_pin) {
            return &ranges[i - 1];
        }
    }

    return NULL;
}

static const RK3588IOCElectricalRange *
rk3588_ioc_find_electrical_range(unsigned int pin)
{
    for (size_t i = ARRAY_SIZE(rk3588_ioc_electrical_ranges); i > 0; i--) {
        if (pin >= rk3588_ioc_electrical_ranges[i - 1].start_pin) {
            return &rk3588_ioc_electrical_ranges[i - 1];
        }
    }

    return NULL;
}

static unsigned int rk3588_ioc_drive_width(unsigned int pin)
{
    for (unsigned int i = 0;
         i < ARRAY_SIZE(rk3588_ioc_drive_width_ranges); i++) {
        const RK3588IOCDriveWidthRange *range =
            &rk3588_ioc_drive_width_ranges[i];

        if (pin >= range->start_pin && pin < range->end_pin) {
            return range->width;
        }
    }

    return RK3588_IOC_DRIVE_WIDTH_3BIT;
}

static bool rk3588_ioc_input_location(unsigned int pin,
                                      RK3588IOCInputLocation *loc)
{
    const RK3588IOCElectricalRange *range;

    if (!rk3588_ioc_pad_is_valid(pin)) {
        return false;
    }

    range = rk3588_ioc_find_electrical_range(pin);
    if (!range) {
        return false;
    }

    loc->region = range->region;
    loc->offset = range->pull_offset + range->ie_delta;
    loc->bit = rk3588_ioc_pin_bit(pin);
    return true;
}

static bool rk3588_ioc_input_enabled(RK3588IOCState *s, unsigned int pin)
{
    RK3588IOCInputLocation loc;

    if (!rk3588_ioc_input_location(pin, &loc)) {
        return false;
    }

    return extract32(s->regs[loc.region][loc.offset / sizeof(uint32_t)],
                     loc.bit, RK3588_IOC_SINGLE_BIT_WIDTH);
}

/*
 * PMU_IOC has per-pin PDIS bits.  The VCCIO and eMMC blocks have one PDIS
 * bit per GPIO supply domain, so all pads in that domain share the control.
 */
static bool rk3588_ioc_pdis_location(unsigned int pin,
                                     RK3588IOCInputLocation *loc)
{
    if (!rk3588_ioc_pad_is_valid(pin)) {
        return false;
    }

    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_ioc_pdis_ranges); i++) {
        const RK3588IOCPdisRange *range = &rk3588_ioc_pdis_ranges[i];

        if (pin >= range->start_pin && pin < range->end_pin) {
            loc->region = range->region;
            loc->offset = range->offset;
            loc->bit = range->first_bit +
                       (range->per_pin ? pin - range->start_pin : 0);
            return true;
        }
    }

    return false;
}

static bool rk3588_ioc_pdis_enabled(RK3588IOCState *s, unsigned int pin)
{
    RK3588IOCInputLocation loc;

    if (!rk3588_ioc_pdis_location(pin, &loc)) {
        return false;
    }

    return extract32(s->regs[loc.region][loc.offset / sizeof(uint32_t)],
                     loc.bit, RK3588_IOC_SINGLE_BIT_WIDTH);
}

static bool rk3588_ioc_affects_input(unsigned int pin,
                                     enum RK3588IOCRegionId region,
                                     hwaddr offset)
{
    RK3588IOCInputLocation input_loc;
    RK3588IOCInputLocation pdis_loc;
    const RK3588IOCElectricalRange *electrical =
        rk3588_ioc_find_electrical_range(pin);

    return (rk3588_ioc_input_location(pin, &input_loc) &&
            input_loc.region == region && input_loc.offset == offset) ||
           (rk3588_ioc_pdis_location(pin, &pdis_loc) &&
            pdis_loc.region == region && pdis_loc.offset == offset) ||
           (electrical && electrical->region == region &&
            (electrical->pull_offset == offset ||
             electrical->pull_offset + electrical->smt_delta == offset));
}

static int rk3588_ioc_pull_level(RK3588IOCState *s, unsigned int pin)
{
    const RK3588IOCElectricalRange *range =
        rk3588_ioc_find_electrical_range(pin);
    uint32_t value;

    if (!range || !rk3588_ioc_pad_is_valid(pin) ||
        (s->pin_oe_level[pin] && rk3588_ioc_pdis_enabled(s, pin))) {
        return -1;
    }

    value = extract32(s->regs[range->region]
                              [range->pull_offset / sizeof(uint32_t)],
                      rk3588_ioc_pull_shift(pin),
                      RK3588_IOC_PULL_FIELD_BITS);
    switch (value) {
    case RK3588_IOC_PULL_DOWN:
        return 0;
    case RK3588_IOC_PULL_UP:
        return 1;
    default:
        return -1;
    }
}

static void rk3588_ioc_add_write_mask(RK3588IOCState *s,
                                      enum RK3588IOCRegionId region,
                                      hwaddr offset, uint32_t mask)
{
    s->write_mask[region][offset / sizeof(uint32_t)] |= mask;
}

static void rk3588_ioc_build_write_masks(RK3588IOCState *s)
{
    memset(s->write_mask, 0, sizeof(s->write_mask));

    for (unsigned int pin = 0; pin < RK3588_IOC_NUM_GPIO_PINS; pin++) {
        RK3588IOCMuxLocation mux_loc;
        RK3588IOCMuxLocation bus_loc;
        RK3588IOCInputLocation input_loc;
        RK3588IOCInputLocation pdis_loc;
        const RK3588IOCElectricalRange *electrical =
            rk3588_ioc_find_electrical_range(pin);
        const RK3588IOCPinRange *drive_range =
            rk3588_ioc_find_range(rk3588_ioc_drive_ranges,
                                  ARRAY_SIZE(rk3588_ioc_drive_ranges), pin);
        unsigned int width;

        if (!rk3588_ioc_pad_is_valid(pin)) {
            continue;
        }

        if (rk3588_ioc_gpio_mux_location(pin, &mux_loc)) {
            rk3588_ioc_add_write_mask(s, mux_loc.region, mux_loc.offset,
                rk3588_ioc_field_mask(mux_loc.shift,
                                      RK3588_IOC_IOMUX_FIELD_BITS));
        }

        if (rk3588_ioc_gpio_bus_mux_location(pin, &bus_loc)) {
            rk3588_ioc_add_write_mask(s, bus_loc.region, bus_loc.offset,
                rk3588_ioc_field_mask(bus_loc.shift,
                                      RK3588_IOC_IOMUX_FIELD_BITS));
        }

        if (rk3588_ioc_input_location(pin, &input_loc)) {
            rk3588_ioc_add_write_mask(s, input_loc.region, input_loc.offset,
                                      BIT(input_loc.bit));
        }

        if (rk3588_ioc_pdis_location(pin, &pdis_loc)) {
            rk3588_ioc_add_write_mask(s, pdis_loc.region, pdis_loc.offset,
                                      BIT(pdis_loc.bit));
        }

        if (electrical) {
            rk3588_ioc_add_write_mask(s, electrical->region,
                electrical->pull_offset,
                rk3588_ioc_field_mask(rk3588_ioc_pull_shift(pin),
                                      RK3588_IOC_PULL_FIELD_BITS));
            rk3588_ioc_add_write_mask(s, electrical->region,
                electrical->pull_offset + electrical->smt_delta,
                BIT(rk3588_ioc_pin_bit(pin)));
        }

        if (drive_range) {
            width = rk3588_ioc_drive_width(pin);
            rk3588_ioc_add_write_mask(s, drive_range->region,
                drive_range->offset,
                rk3588_ioc_field_mask(rk3588_ioc_drive_shift(pin), width));
        }
    }
}

static void rk3588_ioc_validate_register(RK3588IOCState *s,
                                         enum RK3588IOCRegionId region,
                                         hwaddr offset)
{
    for (unsigned int pin = 0; pin < RK3588_IOC_NUM_GPIO_PINS; pin++) {
        const RK3588IOCPinRange *drive_range =
            rk3588_ioc_find_range(rk3588_ioc_drive_ranges,
                                  ARRAY_SIZE(rk3588_ioc_drive_ranges), pin);
        uint32_t value;
        unsigned int width;

        if (!rk3588_ioc_pad_is_valid(pin)) {
            continue;
        }

        if (drive_range && drive_range->region == region &&
            drive_range->offset == offset) {
            width = rk3588_ioc_drive_width(pin);
            value = extract32(s->regs[region][offset / sizeof(uint32_t)],
                              rk3588_ioc_drive_shift(pin), width);
            if (width == RK3588_IOC_DRIVE_WIDTH_3BIT &&
                (value == RK3588_IOC_DRIVE_RESERVED_CODE_3 ||
                 value == RK3588_IOC_DRIVE_RESERVED_CODE_7)) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "rk3588-ioc: pin %u has reserved drive code\n",
                              pin);
            }
        }
    }
}

static const RK3588IOCPwmRoute *rk3588_ioc_find_pwm_route(
    RK3588IOCState *s, unsigned int pin)
{
    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_ioc_pwm_routes); i++) {
        const RK3588IOCPwmRoute *route = &rk3588_ioc_pwm_routes[i];

        if (route->pin == pin &&
            rk3588_ioc_mux_matches(s, pin, route->function, false)) {
            return route;
        }
    }

    return NULL;
}

static const RK3588IOCSignalRoute *rk3588_ioc_find_signal_route(
    RK3588IOCState *s, unsigned int pin)
{
    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_ioc_signal_routes); i++) {
        const RK3588IOCSignalRoute *route = &rk3588_ioc_signal_routes[i];

        if (route->pin == pin &&
            rk3588_ioc_mux_matches(s, pin, route->function,
                                   route->from_bus)) {
            return route;
        }
    }

    return NULL;
}

static void rk3588_ioc_update_pin(RK3588IOCState *s, unsigned int pin)
{
    const RK3588IOCPwmRoute *route;
    const RK3588IOCSignalRoute *signal;
    int level;
    int oe;

    if (!rk3588_ioc_pad_is_valid(pin)) {
        return;
    }

    if (rk3588_ioc_is_gpio(s, pin)) {
        level = s->gpio_level[pin];
        oe = s->gpio_oe[pin];
    } else {
        route = rk3588_ioc_find_pwm_route(s, pin);
        signal = rk3588_ioc_find_signal_route(s, pin);
        if (route) {
            level = s->pwm_level[route->pwm];
            oe = 1;
        } else if (!signal) {
            level = 0;
            oe = 0;
        } else {
            switch (signal->type) {
            case RK3588_IOC_SIGNAL_UART_TX:
                level = s->uart_tx_level[signal->index];
                oe = 1;
                break;
            case RK3588_IOC_SIGNAL_SPI_SCLK:
                level = s->spi_sclk_level[signal->index];
                oe = 1;
                break;
            case RK3588_IOC_SIGNAL_SPI_MOSI:
                level = s->spi_mosi_level[signal->index];
                oe = 1;
                break;
            case RK3588_IOC_SIGNAL_SPI_CS:
                level = s->spi_cs_level[signal->index];
                oe = 1;
                break;
            case RK3588_IOC_SIGNAL_I2C_SCL:
                level = 0;
                oe = s->i2c_scl_low[signal->index];
                break;
            case RK3588_IOC_SIGNAL_I2C_SDA:
                level = 0;
                oe = s->i2c_sda_low[signal->index];
                break;
            default:
                level = 0;
                oe = 0;
                break;
            }
        }
    }

    s->pin_oe_level[pin] = !!oe;
    qemu_set_irq(s->pin_out[pin], level);
    qemu_set_irq(s->pin_oe[pin], oe);
}

static int rk3588_ioc_pad_input_level(RK3588IOCState *s, unsigned int pin)
{
    int level;

    if (!rk3588_ioc_input_enabled(s, pin)) {
        return 0;
    }
    if (s->pin_driven[pin]) {
        return s->pin_level[pin];
    }

    level = rk3588_ioc_pull_level(s, pin);
    return level < 0 ? 0 : level;
}

static void rk3588_ioc_refresh_routed_inputs(RK3588IOCState *s,
                                             RK3588IOCSignalType type,
                                             qemu_irq *lines,
                                             unsigned int count, int idle)
{
    for (unsigned int i = 0; i < count; i++) {
        qemu_set_irq(lines[i], idle);
    }
    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_ioc_signal_routes); i++) {
        const RK3588IOCSignalRoute *route = &rk3588_ioc_signal_routes[i];

        if (route->type == type &&
            rk3588_ioc_find_signal_route(s, route->pin) == route) {
            qemu_set_irq(lines[route->index],
                         rk3588_ioc_pad_input_level(s, route->pin));
        }
    }
}

static void rk3588_ioc_refresh_all_inputs(RK3588IOCState *s)
{
    rk3588_ioc_refresh_routed_inputs(s, RK3588_IOC_SIGNAL_SPI_MISO,
                                     s->spi_miso, RK3588_IOC_NUM_SPIS,
                                     RK3588_IOC_LINE_LOW);
    rk3588_ioc_refresh_routed_inputs(s, RK3588_IOC_SIGNAL_UART_RX,
                                     s->uart_rx, RK3588_IOC_NUM_UARTS,
                                     RK3588_IOC_LINE_HIGH);
}

static void rk3588_ioc_update_pin_input(RK3588IOCState *s, unsigned int pin)
{
    int level;

    if (!rk3588_ioc_pad_is_valid(pin)) {
        return;
    }

    level = rk3588_ioc_pad_input_level(s, pin);
    if (rk3588_ioc_is_gpio(s, pin)) {
        qemu_set_irq(s->gpio_in[pin], level);
    }

    rk3588_ioc_refresh_all_inputs(s);
}

static void rk3588_ioc_update_register(RK3588IOCState *s,
                                       enum RK3588IOCRegionId region,
                                       hwaddr offset)
{
    for (unsigned int pin = 0; pin < RK3588_IOC_NUM_GPIO_PINS; pin++) {
        RK3588IOCMuxLocation loc;
        RK3588IOCMuxLocation bus_loc;
        bool primary_match;
        bool bus_match;
        bool input_match;

        if (!rk3588_ioc_gpio_mux_location(pin, &loc)) {
            continue;
        }
        primary_match = loc.region == region && loc.offset == offset;
        bus_match = rk3588_ioc_gpio_bus_mux_location(pin, &bus_loc) &&
                    bus_loc.region == region && bus_loc.offset == offset;
        input_match = rk3588_ioc_affects_input(pin, region, offset);
        if (primary_match || bus_match) {
            rk3588_ioc_update_pin(s, pin);
            rk3588_ioc_update_pin_input(s, pin);
        } else if (input_match) {
            rk3588_ioc_update_pin_input(s, pin);
        }
    }
}

static void rk3588_ioc_update_all_pins(RK3588IOCState *s)
{
    for (unsigned int pin = 0; pin < RK3588_IOC_NUM_GPIO_PINS; pin++) {
        rk3588_ioc_update_pin(s, pin);
        rk3588_ioc_update_pin_input(s, pin);
    }
}

static bool rk3588_ioc_valid_reg_access(uint32_t region_size, hwaddr offset,
                                        unsigned int size)
{
    return offset + size <= region_size &&
           !(offset % RK3588_IOC_REG_SIZE) &&
           size == RK3588_IOC_REG_SIZE;
}

static uint64_t rk3588_ioc_read(void *opaque, hwaddr offset, unsigned size)
{
    RK3588IOCRegion *region = opaque;
    RK3588IOCState *s = region->ioc;
    uint32_t region_size = rk3588_ioc_region_sizes[region->id];

    if (!rk3588_ioc_valid_reg_access(region_size, offset, size)) {
        return 0;
    }

    return s->regs[region->id][offset / sizeof(uint32_t)];
}

static void rk3588_ioc_write(void *opaque, hwaddr offset, uint64_t value,
                             unsigned size)
{
    RK3588IOCRegion *region = opaque;
    RK3588IOCState *s = region->ioc;
    uint32_t region_size = rk3588_ioc_region_sizes[region->id];
    uint32_t *reg;
    uint32_t old, write_mask;

    if (!rk3588_ioc_valid_reg_access(region_size, offset, size)) {
        return;
    }
    reg = &s->regs[region->id][offset / sizeof(uint32_t)];
    old = *reg;
    if (region->id == RK3588_IOC_PMU1 &&
        offset == RK3588_IOC_PMU1_XIN_CON) {
        /* XIN_CON is a normal RW register with no HIWORD write enable. */
        *reg = (old & ~RK3588_IOC_XIN_CON_WRITE_MASK) |
               (value & RK3588_IOC_XIN_CON_WRITE_MASK);
    } else {
        /*
         * Other IOC registers require a nonzero HIWORD write mask.  A zero
         * HIWORD is not a full-register write and has no side effects.
         */
        if (!extract32(value, RK3588_IOC_HIWORD_SHIFT,
                       RK3588_IOC_HIWORD_BITS)) {
            return;
        }
        write_mask = s->write_mask[region->id][offset / sizeof(uint32_t)];
        *reg = rockchip_syscon_update_u32(old, value, write_mask);
    }

    if (*reg != old) {
        rk3588_ioc_validate_register(s, region->id, offset);
        rk3588_ioc_update_register(s, region->id, offset);
    }
}

static const MemoryRegionOps rk3588_ioc_ops = {
    .read = rk3588_ioc_read,
    .write = rk3588_ioc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
        .unaligned = false,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
        .unaligned = false,
    },
};

static void rk3588_ioc_set_gpio_out(void *opaque, int pin, int level)
{
    RK3588IOCState *s = opaque;

    if (s->gpio_level[pin] == !!level) {
        return;
    }
    s->gpio_level[pin] = !!level;
    if (rk3588_ioc_is_gpio(s, pin)) {
        rk3588_ioc_update_pin(s, pin);
    }
}

static void rk3588_ioc_set_gpio_oe(void *opaque, int pin, int level)
{
    RK3588IOCState *s = opaque;

    if (s->gpio_oe[pin] == !!level) {
        return;
    }
    s->gpio_oe[pin] = !!level;
    if (rk3588_ioc_is_gpio(s, pin)) {
        rk3588_ioc_update_pin(s, pin);
        if (rk3588_ioc_pdis_enabled(s, pin)) {
            rk3588_ioc_update_pin_input(s, pin);
        }
    }
}

static void rk3588_ioc_set_pwm_out(void *opaque, int pwm, int level)
{
    RK3588IOCState *s = opaque;

    if (s->pwm_level[pwm] == !!level) {
        return;
    }
    s->pwm_level[pwm] = !!level;
    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_ioc_pwm_routes); i++) {
        const RK3588IOCPwmRoute *route = &rk3588_ioc_pwm_routes[i];

        if (route->pwm == pwm &&
            rk3588_ioc_mux_matches(s, route->pin, route->function, false)) {
            rk3588_ioc_update_pin(s, route->pin);
        }
    }
}

static void rk3588_ioc_route_signal(RK3588IOCState *s,
                                    RK3588IOCSignalType type,
                                    unsigned int index)
{
    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_ioc_signal_routes); i++) {
        const RK3588IOCSignalRoute *route = &rk3588_ioc_signal_routes[i];

        if (route->type == type && route->index == index &&
            rk3588_ioc_find_signal_route(s, route->pin) == route) {
            rk3588_ioc_update_pin(s, route->pin);
        }
    }
}

static void rk3588_ioc_set_spi_sclk(void *opaque, int spi, int level)
{
    RK3588IOCState *s = opaque;

    if (s->spi_sclk_level[spi] == !!level) {
        return;
    }
    s->spi_sclk_level[spi] = !!level;
    rk3588_ioc_route_signal(s, RK3588_IOC_SIGNAL_SPI_SCLK, spi);
}

static void rk3588_ioc_set_uart_tx(void *opaque, int uart, int level)
{
    RK3588IOCState *s = opaque;

    if (s->uart_tx_level[uart] == !!level) {
        return;
    }
    s->uart_tx_level[uart] = !!level;
    rk3588_ioc_route_signal(s, RK3588_IOC_SIGNAL_UART_TX, uart);
}

static void rk3588_ioc_set_spi_mosi(void *opaque, int spi, int level)
{
    RK3588IOCState *s = opaque;

    if (s->spi_mosi_level[spi] == !!level) {
        return;
    }
    s->spi_mosi_level[spi] = !!level;
    rk3588_ioc_route_signal(s, RK3588_IOC_SIGNAL_SPI_MOSI, spi);
}

static void rk3588_ioc_set_spi_cs(void *opaque, int cs, int level)
{
    RK3588IOCState *s = opaque;

    if (s->spi_cs_level[cs] == !!level) {
        return;
    }
    s->spi_cs_level[cs] = !!level;
    rk3588_ioc_route_signal(s, RK3588_IOC_SIGNAL_SPI_CS, cs);
}

static void rk3588_ioc_set_i2c_scl_low(void *opaque, int i2c, int level)
{
    RK3588IOCState *s = opaque;

    if (s->i2c_scl_low[i2c] == !!level) {
        return;
    }
    s->i2c_scl_low[i2c] = !!level;
    rk3588_ioc_route_signal(s, RK3588_IOC_SIGNAL_I2C_SCL, i2c);
}

static void rk3588_ioc_set_i2c_sda_low(void *opaque, int i2c, int level)
{
    RK3588IOCState *s = opaque;

    if (s->i2c_sda_low[i2c] == !!level) {
        return;
    }
    s->i2c_sda_low[i2c] = !!level;
    rk3588_ioc_route_signal(s, RK3588_IOC_SIGNAL_I2C_SDA, i2c);
}

static void rk3588_ioc_set_pin_in(void *opaque, int pin, int level)
{
    RK3588IOCState *s = opaque;

    if (level < 0 && !s->pin_driven[pin]) {
        return;
    }
    if (level >= 0 && s->pin_driven[pin] &&
        s->pin_level[pin] == !!level) {
        return;
    }
    if (level < 0) {
        s->pin_driven[pin] = false;
    } else {
        s->pin_level[pin] = !!level;
        s->pin_driven[pin] = true;
    }
    rk3588_ioc_update_pin_input(s, pin);
}

void rk3588_ioc_reset_state(DeviceState *dev)
{
    RK3588IOCState *s = RK3588_IOC(dev);

    memset(s->regs, 0, sizeof(s->regs));
    memset(s->gpio_level, 0, sizeof(s->gpio_level));
    memset(s->gpio_oe, 0, sizeof(s->gpio_oe));
    memset(s->spi_sclk_level, 0, sizeof(s->spi_sclk_level));
    memset(s->spi_mosi_level, 0, sizeof(s->spi_mosi_level));
    memset(s->pwm_level, 0, sizeof(s->pwm_level));
    memset(s->pin_oe_level, 0, sizeof(s->pin_oe_level));
    /*
     * pin_level and pin_driven are board or external-device inputs.  They are
     * outside the SoC reset domain and must remain connected across warm reset.
     */
    for (unsigned int i = 0; i < RK3588_IOC_NUM_UARTS; i++) {
        s->uart_tx_level[i] = RK3588_IOC_LINE_HIGH;
    }
    for (unsigned int i = 0;
         i < RK3588_IOC_NUM_SPIS * RK3588_IOC_SPI_CS_PER_CONTROLLER; i++) {
        s->spi_cs_level[i] = RK3588_IOC_LINE_HIGH;
    }
    memset(s->i2c_scl_low, 0, sizeof(s->i2c_scl_low));
    memset(s->i2c_sda_low, 0, sizeof(s->i2c_sda_low));

    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_ioc_resets); i++) {
        const RK3588IOCResetValue *reset = &rk3588_ioc_resets[i];

        s->regs[reset->region][reset->offset / sizeof(uint32_t)] =
            reset->value;
    }

    rk3588_ioc_refresh_all_inputs(s);
    rk3588_ioc_update_all_pins(s);
}

static int rk3588_ioc_post_load(void *opaque, int version_id)
{
    RK3588IOCState *s = opaque;

    rk3588_ioc_refresh_all_inputs(s);
    rk3588_ioc_update_all_pins(s);

    return 0;
}

static const VMStateDescription vmstate_rk3588_ioc = {
    .name = TYPE_RK3588_IOC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rk3588_ioc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_2DARRAY(regs, RK3588IOCState,
                              RK3588_IOC_NUM_REGIONS,
                              RK3588_IOC_MAX_WORDS),
        VMSTATE_UINT32_ARRAY(gpio_level, RK3588IOCState,
                             RK3588_IOC_NUM_GPIO_PINS),
        VMSTATE_UINT32_ARRAY(gpio_oe, RK3588IOCState,
                             RK3588_IOC_NUM_GPIO_PINS),
        VMSTATE_UINT32_ARRAY(uart_tx_level, RK3588IOCState,
                             RK3588_IOC_NUM_UARTS),
        VMSTATE_UINT32_ARRAY(spi_sclk_level, RK3588IOCState,
                             RK3588_IOC_NUM_SPIS),
        VMSTATE_UINT32_ARRAY(spi_mosi_level, RK3588IOCState,
                             RK3588_IOC_NUM_SPIS),
        VMSTATE_UINT32_ARRAY(spi_cs_level, RK3588IOCState,
                             RK3588_IOC_NUM_SPIS *
                             RK3588_IOC_SPI_CS_PER_CONTROLLER),
        VMSTATE_UINT32_ARRAY(i2c_scl_low, RK3588IOCState,
                             RK3588_IOC_NUM_I2CS),
        VMSTATE_UINT32_ARRAY(i2c_sda_low, RK3588IOCState,
                             RK3588_IOC_NUM_I2CS),
        VMSTATE_UINT32_ARRAY(pwm_level, RK3588IOCState,
                             RK3588_IOC_NUM_PWM_PINS),
        VMSTATE_UINT32_ARRAY(pin_level, RK3588IOCState,
                             RK3588_IOC_NUM_GPIO_PINS),
        VMSTATE_UINT32_ARRAY(pin_oe_level, RK3588IOCState,
                             RK3588_IOC_NUM_GPIO_PINS),
        VMSTATE_BOOL_ARRAY(pin_driven, RK3588IOCState,
                           RK3588_IOC_NUM_GPIO_PINS),
        VMSTATE_END_OF_LIST(),
    },
};

static void rk3588_ioc_init(Object *obj)
{
    RK3588IOCState *s = RK3588_IOC(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);
    DeviceState *dev = DEVICE(obj);
    static const char * const names[RK3588_IOC_NUM_REGIONS] = {
        [RK3588_IOC_PMU1] = "rk3588-ioc-pmu1",
        [RK3588_IOC_PMU2] = "rk3588-ioc-pmu2",
        [RK3588_IOC_BUS] = "rk3588-ioc-bus",
        [RK3588_IOC_VCCIO1_4] = "rk3588-ioc-vccio1-4",
        [RK3588_IOC_VCCIO3_5] = "rk3588-ioc-vccio3-5",
        [RK3588_IOC_VCCIO2] = "rk3588-ioc-vccio2",
        [RK3588_IOC_VCCIO6] = "rk3588-ioc-vccio6",
        [RK3588_IOC_EMMC] = "rk3588-ioc-emmc",
    };

    for (unsigned int i = 0; i < RK3588_IOC_NUM_REGIONS; i++) {
        RK3588IOCRegion *region = &s->region[i];

        region->ioc = s;
        region->id = i;
        memory_region_init_io(&region->mem, obj, &rk3588_ioc_ops, region,
                              names[i], rk3588_ioc_region_sizes[i]);
        sysbus_init_mmio(sbd, &region->mem);
    }

    rk3588_ioc_build_write_masks(s);

    qdev_init_gpio_in_named(dev, rk3588_ioc_set_gpio_out, "gpio-out",
                            RK3588_IOC_NUM_GPIO_PINS);
    qdev_init_gpio_in_named(dev, rk3588_ioc_set_gpio_oe, "gpio-oe",
                            RK3588_IOC_NUM_GPIO_PINS);
    qdev_init_gpio_out_named(dev, s->gpio_in, "gpio-in",
                             RK3588_IOC_NUM_GPIO_PINS);
    qdev_init_gpio_in_named(dev, rk3588_ioc_set_pwm_out, "pwm-out",
                            RK3588_IOC_NUM_PWM_PINS);
    qdev_init_gpio_in_named(dev, rk3588_ioc_set_uart_tx, "uart-tx",
                            RK3588_IOC_NUM_UARTS);
    qdev_init_gpio_out_named(dev, s->uart_rx, "uart-rx",
                             RK3588_IOC_NUM_UARTS);
    qdev_init_gpio_in_named(dev, rk3588_ioc_set_spi_sclk, "spi-sclk",
                            RK3588_IOC_NUM_SPIS);
    qdev_init_gpio_in_named(dev, rk3588_ioc_set_spi_mosi, "spi-mosi",
                            RK3588_IOC_NUM_SPIS);
    qdev_init_gpio_in_named(dev, rk3588_ioc_set_spi_cs, "spi-cs",
                            RK3588_IOC_NUM_SPIS *
                            RK3588_IOC_SPI_CS_PER_CONTROLLER);
    qdev_init_gpio_out_named(dev, s->spi_miso, "spi-miso",
                             RK3588_IOC_NUM_SPIS);
    qdev_init_gpio_in_named(dev, rk3588_ioc_set_i2c_scl_low, "i2c-scl-low",
                            RK3588_IOC_NUM_I2CS);
    qdev_init_gpio_in_named(dev, rk3588_ioc_set_i2c_sda_low, "i2c-sda-low",
                            RK3588_IOC_NUM_I2CS);
    qdev_init_gpio_in_named(dev, rk3588_ioc_set_pin_in, "pin-in",
                            RK3588_IOC_NUM_GPIO_PINS);
    qdev_init_gpio_out_named(dev, s->pin_out, "pin-out",
                             RK3588_IOC_NUM_GPIO_PINS);
    qdev_init_gpio_out_named(dev, s->pin_oe, "pin-oe",
                             RK3588_IOC_NUM_GPIO_PINS);
}

static void rk3588_ioc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Rockchip RK3588 IO controller and pin multiplexer";
    dc->user_creatable = false;
    dc->vmsd = &vmstate_rk3588_ioc;
    device_class_set_legacy_reset(dc, rk3588_ioc_reset_state);
}

static const TypeInfo rk3588_ioc_info = {
    .name = TYPE_RK3588_IOC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(RK3588IOCState),
    .instance_init = rk3588_ioc_init,
    .class_init = rk3588_ioc_class_init,
};

static void rk3588_ioc_register_types(void)
{
    type_register_static(&rk3588_ioc_info);
}

type_init(rk3588_ioc_register_types)
