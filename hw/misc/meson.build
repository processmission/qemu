system_ss.add(when: 'CONFIG_APPLESMC', if_true: files('applesmc.c'))
system_ss.add(when: 'CONFIG_EDU', if_true: files('edu.c'))
system_ss.add(when: 'CONFIG_FW_CFG_DMA', if_true: files('vmcoreinfo.c'))
system_ss.add(when: 'CONFIG_ISA_DEBUG', if_true: files('debugexit.c'))
system_ss.add(when: 'CONFIG_ISA_TESTDEV', if_true: files('pc-testdev.c'))
system_ss.add(when: 'CONFIG_STC8G_MDU', if_true: files('stc8g_mdu.c'))
system_ss.add(when: 'CONFIG_STC8G_LVD', if_true: files('stc8g_lvd.c'))
system_ss.add(when: 'CONFIG_PCI_TESTDEV', if_true: files('pci-testdev.c'))
system_ss.add(when: 'CONFIG_IOMMU_TESTDEV', if_true: files('iommu-testdev.c'))
system_ss.add(when: 'CONFIG_UNIMP', if_true: files('unimp.c'))
system_ss.add(when: 'CONFIG_EMPTY_SLOT', if_true: files('empty_slot.c'))
system_ss.add(when: 'CONFIG_LED', if_true: files('led.c'))
system_ss.add(when: 'CONFIG_PVPANIC_COMMON', if_true: files('pvpanic.c'))
system_ss.add(when: 'CONFIG_ROCKCHIP_SYSCON', if_true: files('rockchip_syscon.c'))
system_ss.add(when: 'CONFIG_ROCKCHIP_CRYPTO_V2', if_true: files('rockchip_crypto_v2.c'))
# ARM devices
system_ss.add(when: 'CONFIG_PL310', if_true: files('arm_l2x0.c'))
system_ss.add(when: 'CONFIG_INTEGRATOR_DEBUG', if_true: files('arm_integrator_debug.c'))
system_ss.add(when: 'CONFIG_A9SCU', if_true: files('a9scu.c'))
system_ss.add(when: 'CONFIG_ARM11SCU', if_true: files('arm11scu.c'))
system_ss.add(when: 'CONFIG_PHYTIUM_E2000', if_true: files('phytium_e2000_ddr.c'))
system_ss.add(when: 'CONFIG_PHYTIUM_E2000', if_true: files('phytium_e2000_mhu.c'))
system_ss.add(when: 'CONFIG_PHYTIUM_E2000', if_true: files('phytium_e2000_pbr.c'))
system_ss.add(when: 'CONFIG_PHYTIUM_E2000', if_true: files('phytium_e2000_rng.c'))

system_ss.add(when: 'CONFIG_ARM_V7M', if_true: files('armv7m_ras.c'))

# Mac devices
system_ss.add(when: 'CONFIG_MOS6522', if_true: files('mos6522.c'))
stub_ss.add(files('mos6522-stub.c'))
system_ss.add(when: 'CONFIG_DJMEMC', if_true: files('djmemc.c'))
system_ss.add(when: 'CONFIG_IOSB', if_true: files('iosb.c'))

# virt devices
system_ss.add(when: 'CONFIG_VIRT_CTRL', if_true: files('virt_ctrl.c'))

# RISC-V devices
system_ss.add(when: 'CONFIG_MCHP_PFSOC_DMC', if_true: files('mchp_pfsoc_dmc.c'))
system_ss.add(when: 'CONFIG_MCHP_PFSOC_IOSCB', if_true: files('mchp_pfsoc_ioscb.c'))
system_ss.add(when: 'CONFIG_MCHP_PFSOC_L2CC', if_true: files('mchp_pfsoc_l2cc.c'))
system_ss.add(when: 'CONFIG_MCHP_PFSOC_SYSREG', if_true: files('mchp_pfsoc_sysreg.c'))
system_ss.add(when: 'CONFIG_SIFIVE_TEST', if_true: files('sifive_test.c'))
system_ss.add(when: 'CONFIG_SIFIVE_E_PRCI', if_true: files('sifive_e_prci.c'))
system_ss.add(when: 'CONFIG_SIFIVE_E_AON', if_true: files('sifive_e_aon.c'))
system_ss.add(when: 'CONFIG_SIFIVE_U_OTP', if_true: files('sifive_u_otp.c'))
system_ss.add(when: 'CONFIG_SIFIVE_U_PRCI', if_true: files('sifive_u_prci.c'))
system_ss.add(when: 'CONFIG_SOPHGO_CV1800B_CLK', if_true: files('cv1800b_clk.c'))
system_ss.add(when: 'CONFIG_K230_HI_SYS_CFG', if_true: files('k230_hi_sys_cfg.c'))
system_ss.add(when: 'CONFIG_K230_HARDLOCK', if_true: files('k230_hardlock.c'))
system_ss.add(when: 'CONFIG_K230_TSENSOR', if_true: files('k230_tsensor.c'))
system_ss.add(when: 'CONFIG_K230_GPIO', if_true: files('k230_gpio.c'))
system_ss.add(when: 'CONFIG_K230_IOMUX', if_true: files('k230_iomux.c'))
system_ss.add(when: 'CONFIG_K230_PMU', if_true: files('k230_pmu.c'))
system_ss.add(when: 'CONFIG_K230_REGS', if_true: files('k230_regs.c'))
system_ss.add(when: 'CONFIG_K230_I2S', if_true: files('k230_i2s.c'))
system_ss.add(when: 'CONFIG_K230_KPU', if_true: files('k230_kpu.c'))
system_ss.add(when: 'CONFIG_K230_NONAI_2D', if_true: files('k230_nonai_2d.c'))
system_ss.add(when: 'CONFIG_K230_DEWARP', if_true: files('k230_dewarp.c'))
system_ss.add(when: 'CONFIG_K230_ISP', if_true: files('k230_isp.c'))
system_ss.add(when: 'CONFIG_K230_RX_CSI', if_true: files('k230_rx_csi.c'))
system_ss.add(when: 'CONFIG_K230_ADC', if_true: files('k230_adc.c'))
system_ss.add(when: 'CONFIG_K230_PWM', if_true: files('k230_pwm.c'))
system_ss.add(when: 'CONFIG_K230_TIMER', if_true: files('k230_timer.c'))
system_ss.add(when: 'CONFIG_K230_SYSCTL', if_true: files('k230_sysctl.c'))
system_ss.add(when: 'CONFIG_K230_SECURITY', if_true: files('k230_security.c'))
system_ss.add(when: 'CONFIG_K230_UGZIP', if_true: files('k230_ugzip.c'))

subdir('macio')

# ivshmem devices
system_ss.add(when: 'CONFIG_IVSHMEM_DEVICE', if_true: files('ivshmem-pci.c'))
system_ss.add(when: 'CONFIG_IVSHMEM_FLAT_DEVICE', if_true: files('ivshmem-flat.c'))

system_ss.add(when: 'CONFIG_ALLWINNER_SRAMC', if_true: files('allwinner-sramc.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_A10_CCM', if_true: files('allwinner-a10-ccm.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_A10_DRAMC', if_true: files('allwinner-a10-dramc.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-h3-ccu.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-cpucfg.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-h3-dramc.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-h3-sysctrl.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-sid.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_R40', if_true: files('allwinner-r40-ccu.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_R40', if_true: files('allwinner-r40-dramc.c'))
system_ss.add(when: 'CONFIG_AXP2XX_PMU', if_true: files('axp2xx.c'))
system_ss.add(when: 'CONFIG_REALVIEW', if_true: files('arm_sysctl.c'))
system_ss.add(when: 'CONFIG_ECCMEMCTL', if_true: files('eccmemctl.c'))
system_ss.add(when: 'CONFIG_EXYNOS4', if_true: files('exynos4210_pmu.c', 'exynos4210_clk.c', 'exynos4210_rng.c'))
system_ss.add(when: 'CONFIG_FSL_IMX8MP_ANALOG', if_true: files('imx8mp_analog.c'))
system_ss.add(when: 'CONFIG_FSL_IMX8MP_CCM', if_true: files('imx8mp_ccm.c'))
system_ss.add(when: 'CONFIG_IMX', if_true: files(
  'imx25_ccm.c',
  'imx31_ccm.c',
  'imx6_ccm.c',
  'imx6_src.c',
  'imx6ul_ccm.c',
  'imx7_ccm.c',
  'imx7_src.c',
  'imx7_gpr.c',
  'imx7_snvs.c',
  'imx_ccm.c',
  'imx_rngc.c',
))
system_ss.add(when: 'CONFIG_MAX78000_AES', if_true: files('max78000_aes.c'))
system_ss.add(when: 'CONFIG_MAX78000_GCR', if_true: files('max78000_gcr.c'))
system_ss.add(when: 'CONFIG_MAX78000_ICC', if_true: files('max78000_icc.c'))
system_ss.add(when: 'CONFIG_MAX78000_TRNG', if_true: files('max78000_trng.c'))
system_ss.add(when: 'CONFIG_NPCM7XX', if_true: files(
  'npcm_clk.c',
  'npcm_gcr.c',
  'npcm7xx_mft.c',
  'npcm7xx_pwm.c',
  'npcm7xx_rng.c',
))
system_ss.add(when: 'CONFIG_OMAP', if_true: files(
  'omap_clk.c',
))
system_ss.add(when: 'CONFIG_RASPI', if_true: files(
  'bcm2835_mbox.c',
  'bcm2835_mphi.c',
  'bcm2835_property.c',
  'bcm2835_rng.c',
  'bcm2835_thermal.c',
  'bcm2835_cprman.c',
  'bcm2835_powermgt.c',
))
system_ss.add(when: 'CONFIG_SLAVIO', if_true: files('slavio_misc.c'))
system_ss.add(when: 'CONFIG_ZYNQ', if_true: files('zynq_slcr.c'))
system_ss.add(when: 'CONFIG_XLNX_ZYNQ_DDRC', if_true: files('xlnx-zynq-ddrc.c'))
system_ss.add(when: 'CONFIG_XLNX_ZYNQMP_ARM', if_true: files('xlnx-zynqmp-crf.c'))
system_ss.add(when: 'CONFIG_XLNX_ZYNQMP_ARM', if_true: files('xlnx-zynqmp-apu-ctrl.c'))
system_ss.add(when: 'CONFIG_XLNX_VERSAL', if_true: files(
  'xlnx-versal-crl.c',
  'xlnx-versal-xramc.c',
  'xlnx-versal-pmc-iou-slcr.c',
  'xlnx-versal-cfu.c',
  'xlnx-cfi-if.c',
  'xlnx-versal-cframe-reg.c',
))
system_ss.add(when: 'CONFIG_XLNX_VERSAL_TRNG', if_true: files(
  'xlnx-versal-trng.c',
))
system_ss.add(when: 'CONFIG_STM32_RCC', if_true: files('stm32_rcc.c'))
system_ss.add(when: 'CONFIG_STM32F2XX_SYSCFG', if_true: files('stm32f2xx_syscfg.c'))
system_ss.add(when: 'CONFIG_STM32F4XX_SYSCFG', if_true: files('stm32f4xx_syscfg.c'))
system_ss.add(when: 'CONFIG_STM32F4XX_EXTI', if_true: files('stm32f4xx_exti.c'))
system_ss.add(when: 'CONFIG_STM32L4X5_EXTI', if_true: files('stm32l4x5_exti.c'))
system_ss.add(when: 'CONFIG_STM32L4X5_SYSCFG', if_true: files('stm32l4x5_syscfg.c'))
system_ss.add(when: 'CONFIG_STM32L4X5_RCC', if_true: files('stm32l4x5_rcc.c'))
system_ss.add(when: 'CONFIG_STM32G474_RCC', if_true: files('stm32g474_rcc.c'))
system_ss.add(when: 'CONFIG_STM32G474_EXTI', if_true: files('stm32g474_exti.c'))
system_ss.add(when: 'CONFIG_STM32G474_SYSCFG', if_true: files('stm32g474_syscfg.c'))
system_ss.add(when: 'CONFIG_STM32G474_FLASH', if_true: files('stm32g474_flash.c'))
system_ss.add(when: 'CONFIG_STM32G474_PWR', if_true: files('stm32g474_pwr.c'))
system_ss.add(when: 'CONFIG_MPS2_FPGAIO', if_true: files('mps2-fpgaio.c'))
system_ss.add(when: 'CONFIG_MPS2_SCC', if_true: files('mps2-scc.c'))

system_ss.add(when: 'CONFIG_TZ_MPC', if_true: files('tz-mpc.c'))
system_ss.add(when: 'CONFIG_TZ_MSC', if_true: files('tz-msc.c'))
system_ss.add(when: 'CONFIG_TZ_PPC', if_true: files('tz-ppc.c'))
system_ss.add(when: 'CONFIG_IOTKIT_SECCTL', if_true: files('iotkit-secctl.c'))
system_ss.add(when: 'CONFIG_IOTKIT_SYSCTL', if_true: files('iotkit-sysctl.c'))
system_ss.add(when: 'CONFIG_IOTKIT_SYSINFO', if_true: files('iotkit-sysinfo.c'))
system_ss.add(when: 'CONFIG_ARMSSE_CPU_PWRCTRL', if_true: files('armsse-cpu-pwrctrl.c'))
system_ss.add(when: 'CONFIG_ARMSSE_CPUID', if_true: files('armsse-cpuid.c'))
system_ss.add(when: 'CONFIG_ARMSSE_MHU', if_true: files('armsse-mhu.c'))

system_ss.add(when: 'CONFIG_PVPANIC_ISA', if_true: files('pvpanic-isa.c'))
system_ss.add(when: 'CONFIG_PVPANIC_PCI', if_true: files('pvpanic-pci.c'))
system_ss.add(when: 'CONFIG_PVPANIC_MMIO', if_true: files('pvpanic-mmio.c'))
system_ss.add(when: 'CONFIG_AUX', if_true: files('auxbus.c'))
system_ss.add(when: 'CONFIG_ASPEED_SOC', if_true: files(
  'aspeed_hace.c',
  'aspeed_lpc.c',
  'aspeed_ltpi.c',
  'aspeed_pwm.c',
  'aspeed_scu.c',
  'aspeed_sbc.c',
  'aspeed_sdmc.c',
  'aspeed_xdma.c',
  'aspeed_peci.c',
  'aspeed_sli.c'))

system_ss.add(when: 'CONFIG_MSF2', if_true: files('msf2-sysreg.c'))
system_ss.add(when: 'CONFIG_STC8G_SYSCTRL', if_true: files('stc8g_sysctrl.c'))
system_ss.add(when: 'CONFIG_NRF51_SOC', if_true: files('nrf51_rng.c'))

system_ss.add(when: 'CONFIG_GRLIB', if_true: files('grlib_ahb_apb_pnp.c'))

system_ss.add(when: 'CONFIG_I2C_ECHO', if_true: files('i2c-echo.c'))

system_ss.add(when: 'CONFIG_AVR_POWER', if_true: files('avr_power.c'))

system_ss.add(when: 'CONFIG_MAC_VIA', if_true: files('mac_via.c'))

system_ss.add(when: 'CONFIG_RK3588_ATF_DDR', if_true: files('rk3588_atf_ddr.c'))
system_ss.add(when: 'CONFIG_RK3588_TSADC', if_true: files('rk3588_tsadc.c'))
system_ss.add(when: 'CONFIG_RK3588_RNG', if_true: files('rk3588_rng.c'))
system_ss.add(when: 'CONFIG_RK3588_DDR', if_true: files('rk3588_ddr.c'))
system_ss.add(when: 'CONFIG_RK3588_GRF', if_true: files('rk3588_grf.c'))
system_ss.add(when: 'CONFIG_RK3588_IOC', if_true: files('rk3588_ioc.c'))
system_ss.add(when: 'CONFIG_RK3588_PWM', if_true: files('rk3588_pwm.c'))
system_ss.add(when: 'CONFIG_RK3588_SCMI', if_true: files('rk3588_scmi.c'))
system_ss.add(when: 'CONFIG_ROCKCHIP_IOMMU', if_true: files('rockchip_iommu.c'))
system_ss.add(when: 'CONFIG_ROCKCHIP_RKNPU',
              if_true: files('rockchip_rknpu.c'))
system_ss.add(when: 'CONFIG_RK3588_RKNPU', if_true: files('rk3588_rknpu.c'))

system_ss.add(when: 'CONFIG_RK3566_CRU', if_true: files('rk3566_cru.c'))
system_ss.add(when: 'CONFIG_RK3566_SYSTEM', if_true: files('rk3566_system.c'))
system_ss.add(when: 'CONFIG_RK3566_PWM', if_true: files('rk3566_pwm.c'))
system_ss.add(when: 'CONFIG_RK3566_CSI_DPHY', if_true: files('rk3566_csi_dphy.c'))
system_ss.add(when: 'CONFIG_RK3566_RKNPU', if_true: files('rk3566_rknpu.c'))
system_ss.add(when: 'CONFIG_ST25R100', if_true: files('st25r100.c'))

# The ISP and VENC models convert image formats and encode H.264 frames with
# libavutil, libswscale, libavcodec and x264.
rk3566_isp_ss = ss.source_set()
rk3566_isp_libavcodec = dependency('libavcodec', required: false)
rk3566_isp_libavutil = dependency('libavutil', required: false)
rk3566_isp_libswscale = dependency('libswscale', required: false)
if rk3566_isp_libavcodec.found() and rk3566_isp_libavutil.found() and \
   rk3566_isp_libswscale.found()
  rk3566_isp_ss.add(files('rk3566_isp.c'), rk3566_isp_libavcodec,
                    rk3566_isp_libavutil, rk3566_isp_libswscale)
endif
system_ss.add_all(when: 'CONFIG_RK3566_ISP', if_true: rk3566_isp_ss)

rk3566_venc_ss = ss.source_set()
rk3566_venc_libavcodec = dependency('libavcodec', required: false)
rk3566_venc_libavutil = dependency('libavutil', required: false)
rk3566_venc_x264 = dependency('x264', required: false)
if rk3566_venc_libavcodec.found() and rk3566_venc_libavutil.found() and \
   rk3566_venc_x264.found()
  rk3566_venc_ss.add(files('rk3566_venc.c'), rk3566_venc_libavcodec,
                     rk3566_venc_libavutil, rk3566_venc_x264)
endif
system_ss.add_all(when: 'CONFIG_RK3566_VENC', if_true: rk3566_venc_ss)
system_ss.add(when: 'CONFIG_SPACEMIT_K3_CTRL', if_true: files('spacemit-k3.c'))
system_ss.add(when: 'CONFIG_SPACEMIT_K3_PWM', if_true: files('spacemit-k3-pwm.c'))
system_ss.add(when: 'CONFIG_NXP_S32_MC_ME', if_true: files('nxp_s32_mc_me.c'))

specific_ss.add(when: 'CONFIG_MIPS_CPS', if_true: files('mips_cmgcr.c', 'mips_cpc.c'))
specific_ss.add(when: 'CONFIG_MIPS_ITU', if_true: files('mips_itu.c'))

specific_ss.add(when: 'CONFIG_RISCV_MIPS_CMGCR', if_true: files('riscv_cmgcr.c'))
specific_ss.add(when: 'CONFIG_RISCV_MIPS_CPC', if_true: files('riscv_cpc.c'))

system_ss.add(when: 'CONFIG_SBSA_REF', if_true: files('sbsa_ec.c'))

# HPPA devices
system_ss.add(when: 'CONFIG_LASI', if_true: files('lasi.c'))
system_ss.add(when: 'CONFIG_AX650X_DWMAC_GLUE',
              if_true: files('ax650x-dwmac-glue.c'))
system_ss.add(when: 'CONFIG_AX650X_HWSPINLOCK',
              if_true: files('ax650x-hwspinlock.c'))

system_ss.add(when: 'CONFIG_PS2_CDVD', if_true: files('ps2_cdvd.c'))
system_ss.add(when: 'CONFIG_PS2_DEV9', if_true: files('ps2_dev9.c'))
system_ss.add(when: 'CONFIG_PS2_IOP_SSBUS', if_true: files('ps2_iop_ssbus.c'))
system_ss.add(when: 'CONFIG_PS2_MCH', if_true: files('ps2_mch.c'))
system_ss.add(when: 'CONFIG_PS2_SIF', if_true: files('ps2_sif.c'))
system_ss.add(when: 'CONFIG_PS2_SIO2', if_true: files('ps2_sio2.c'))

system_ss.add(when: 'CONFIG_RK3588', if_true: files(
  'rockchip_cru.c',
  'rockchip_otp.c'))
system_ss.add(when: 'CONFIG_SF32LB52X_RTC', if_true: files('sf32lb52x_rtc.c'))
system_ss.add(when: 'CONFIG_SF32LB52X_WDT', if_true: files('sf32lb52x_wdt.c'))
system_ss.add(when: 'CONFIG_SF32LB52X_CRC', if_true: files('sf32lb52x_crc.c'))
system_ss.add(when: 'CONFIG_SF32LB52X_TRNG', if_true: files('sf32lb52x_trng.c'))
system_ss.add(when: 'CONFIG_SF32LB52X_TSEN', if_true: files('sf32lb52x_tsen.c'))
system_ss.add(when: 'CONFIG_SF32LB52X_GPADC', if_true: files('sf32lb52x_gpadc.c'))
system_ss.add(when: 'CONFIG_SF32LB52X_EFUSE', if_true: files('sf32lb52x_efuse.c'))
system_ss.add(when: 'CONFIG_SF32LB52X_MPI', if_true: files('sf32lb52x_mpi.c'))
system_ss.add(when: 'CONFIG_SF32LB52X_MAILBOX', if_true: files('sf32lb52x_mailbox.c'))
