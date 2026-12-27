#!/usr/bin/env python3
#
# Functional test that directly boots an AX650X Ubuntu eMMC image
#
# Copyright (c) 2026 Process Mission
#
# SPDX-License-Identifier: GPL-2.0-or-later

from qemu_test import Asset, LinuxKernelTest
from qemu_test import skipBigDataTest, skipIfMissingCommands


class AX650XUbuntuMachine(LinuxKernelTest):

    ASSET_IMAGES = Asset(
        ('https://github.com/processmission/qemu-machine-images/releases/'
         'download/v1.4.0/aarch64-ax650x-pyramid-v1.4.0.tar.zst'),
        '042713222bd91232e9e5e6998b3ffcea0fa058d4462c1b439d87226e7895e9ba')

    PARTS = (
        'mmcblk0:1536K(uboot),1536K(uboot_bk),1M(env),20M(param),'
        '6M(logo),1M(dtb),64M(kernel),1M(atf),1M(optee),'
        '1M(recovery_dtb),74M(recovery),30380032K(rootfs)'
    )

    @skipIfMissingCommands('zstd')
    @skipBigDataTest()
    def test_aarch64_ax650x_ubuntu_quick_boot(self):
        self.set_machine('ax650x-pyramid')

        archive_path = self.uncompress(
            self.ASSET_IMAGES,
            target='aarch64-ax650x-pyramid-v1.4.0.tar',
            format='zstd')
        self.archive_extract(archive_path, format='tar')

        kernel_path = self.scratch_file('images', 'Image-5.15.73-axera')
        image_path = self.scratch_file('images',
                                       'ax650x-ubuntu-22.04-emmc.qcow2')

        self.require_accelerator('tcg')
        self.vm.set_console()

        kernel_command_line = (
            'console=ttyS0,115200n8 '
            'earlycon=uart8250,mmio32,0x2016000 '
            'root=/dev/mmcblk0p12 rootfstype=ext4 rw rootwait '
            f'blkdevparts={self.PARTS} '
            'systemd.show_status=yes systemd.log_target=console'
        )
        self.vm.add_args(
            '-accel', 'tcg,thread=multi',
            '-cpu', 'cortex-a55',
            '-smp', '8',
            '-m', '2G',
            '-kernel', kernel_path,
            '-append', kernel_command_line,
            '-drive', f'file={image_path},if=sd,format=qcow2,snapshot=on',
            '-display', 'none',
            '-monitor', 'none',
            '-no-reboot',
        )

        self.vm.launch()
        self.wait_for_console_pattern('DWMAC4/5')
        self.wait_for_console_pattern('p12(rootfs)')
        self.wait_for_console_pattern(
            'Mounted root (ext4 filesystem) on device 179:12')
        self.wait_for_console_pattern('AX650X_UBUNTU_READY')
        self.wait_for_console_pattern('AX650X_OS=Ubuntu 22.04.5 LTS')
        self.wait_for_console_pattern('AX650X_CPUS=8')
        self.wait_for_console_pattern('AX650X_ROOT=/dev/mmcblk0p12 ext4')
        self.wait_for_console_pattern('localhost login:')


if __name__ == '__main__':
    LinuxKernelTest.main()
