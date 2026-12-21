mips_system_ss.add(files(
  'cp0_helper.c',
  'r5900_cop2_helper.c',
  'special_helper.c',
  'tlb_helper.c',
  'tx79_fpu_helper.c',
))
mips_system_ss.add(when: ['CONFIG_SEMIHOSTING'],
  if_true: files('mips-semi.c'),
  if_false: files('semihosting-stub.c')
)
mips_system_ss.add(when: 'TARGET_MIPS64', if_true: files(
  'lcsr_helper.c',
))
