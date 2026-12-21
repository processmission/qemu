#!/usr/bin/env python3
#
# Functional test for the SpacemiT K3 Pico-ITX machine
#
# SPDX-License-Identifier: GPL-2.0-or-later

"""
Boot the pinned SpacemiT K3 firmware, Linux and SD-card assets from the
qemu-machine-images release.
"""

from shutil import which

from qemu_test import Asset, QemuSystemTest
from qemu_test import wait_for_console_pattern


class SpacemitK3Test(QemuSystemTest):
    """Test the direct Linux and U-Boot SD-card boot paths."""

    ASSET_IMAGES = Asset(
        'https://github.com/processmission/qemu-machine-images/releases/'
        'download/v1.3.0/riscv64-k3-pico-itx-v1.3.0.tar.zst',
        '7dd5e808447c54c9d7a65569386e10f1c0754f210a8b73a662edb6de25622fc2')

    def _extract_images(self):
        if which('zstd') is None:
            self.skipTest('zstd not found in $PATH')
        archive = self.uncompress(self.ASSET_IMAGES)
        self.archive_extract(archive, format='tar')

    def _image(self, name):
        return self.scratch_file('images/' + name)

    def _wait_for_linux_boot(self):
        panic = 'Kernel panic - not syncing'
        expected = (
            'Linux version 6.18.3-g0ffac20d9ef9',
            ('Machine model: SpacemiT K3 Pico-ITX '
             '(QEMU Linux-first subset)'),
            'SBI specification v2.0 detected',
            'SBI implementation ID=0x1 Version=0x10006',
            ('riscv-timer: Timer interrupt in S-mode is available '
             'via sstc extension'),
            'smp: Brought up 1 node, 8 CPUs',
            ('riscv-imsic: interrupt-controller@e0400000: '
             'per-CPU IDs 511'),
            ('riscv-aplic e0804000.interrupt-controller: '
             '512 interrupts forwarded'),
            'd4017000.serial: ttyS0 at MMIO 0xd4017000',
            ('K3-QEMU: model=SpacemiT K3 Pico-ITX '
             '(QEMU Linux-first subset)'),
            'K3-QEMU: cpus=8',
            'K3-QEMU: Linux boot successful',
            'K3_LINUX_MVP_PASS',
        )

        for pattern in expected:
            wait_for_console_pattern(self, pattern, panic)

    def test_linux_boot(self):
        self._extract_images()
        self.set_machine('k3-pico-itx')

        kernel_command_line = (
            'earlycon=uart8250,mmio32,0xd4017000,115200 '
            'console=ttyS0,115200 rdinit=/init'
        )
        self.vm.add_args('-bios', self._image('fw_dynamic.bin'),
                         '-kernel', self._image('Image'),
                         '-initrd', self._image('k3-qemu-initramfs.cpio.gz'),
                         '-dtb', self._image('k3-pico-itx-qemu.dtb'),
                         '-append', kernel_command_line,
                         '-no-reboot')
        self.vm.set_console()
        self.vm.launch()
        self._wait_for_linux_boot()

    def test_uboot_sd_boot(self):
        self._extract_images()
        self.set_machine('k3-pico-itx')

        self.vm.add_args('-bios', self._image('fw_dynamic.bin'),
                         '-kernel', self._image('u-boot.bin'),
                         '-dtb', self._image('k3-pico-itx-qemu-uboot.dtb'),
                         '-drive', (f'file={self._image("k3-qemu-sd.raw")}'
                                    ',if=sd,format=raw,snapshot=on'),
                         '-no-reboot')
        self.vm.set_console()
        self.vm.launch()

        panic = 'Kernel panic - not syncing'
        wait_for_console_pattern(self, 'U-Boot 2022.10', panic)
        wait_for_console_pattern(self,
                                 'K3-QEMU: Starting kernel from SD', panic)
        self._wait_for_linux_boot()


if __name__ == '__main__':
    QemuSystemTest.main()