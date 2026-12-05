#!/usr/bin/env python3
#
# Functional test for the SpacemiT K1 MusePi Pro machine
#
# SPDX-License-Identifier: GPL-2.0-or-later

"""Boot pinned SpacemiT QEMU firmware and Linux assets from a GitHub release."""

from qemu_test import Asset, QemuSystemTest
from qemu_test import exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern


class SpacemitK1Test(QemuSystemTest):
    """Test the QEMU-configured vendor firmware and Linux boot path."""

    RELEASE_URL = (
        'https://github.com/yeyumeng7799/spacemit-k1-qemu-images/releases/'
        'download/k1-musepi-pro-v1/'
    )
    ASSET_FIRMWARE = Asset(
        RELEASE_URL + 'fw_dynamic.bin',
        '0a7f97753a98a65ce93a77263e5dcd2ea7bbfa92eaf793ce4ea0222ef65a5ae0')
    ASSET_KERNEL = Asset(
        RELEASE_URL + 'Image',
        'd08a1d1e45c7515e5b51b27ed8d169b15072aeaf3091d5ca41c52f8db43df388')
    ASSET_INITRAMFS = Asset(
        RELEASE_URL + 'k1-busybox-initramfs.cpio',
        '7d6e795d7ab423ac108b80d60473917e443d78d3fe8cb420ca64708024ef1500')
    ASSET_DTB = Asset(
        RELEASE_URL + 'k1-musepi-pro-qemu.dtb',
        '3dc806916fc89b94ff4ed8e286fc2bc46a329253f177dfdc48248c2d15b4f293')

    def test_linux_boot(self):
        self.set_machine('musepi-pro')
        self.vm.add_args('-m', '8G',
                         '-bios', self.ASSET_FIRMWARE.fetch(),
                         '-kernel', self.ASSET_KERNEL.fetch(),
                         '-initrd', self.ASSET_INITRAMFS.fetch(),
                         '-dtb', self.ASSET_DTB.fetch(),
                         '-append',
                         'console=ttyS0,115200 '
                         'earlycon=uart8250,mmio32,0xd4017000,115200 '
                         'rdinit=/init',
                         '-no-reboot')
        self.vm.set_console()
        self.vm.launch()

        panic = 'Kernel panic - not syncing'
        for pattern in ('OpenSBI k1-qemu-fe3b1fbb9a21',
                        'Machine model: SpacemiT MusePi Pro',
                        'SBI implementation ID=0x1',
                        'smp: Brought up 1 node, 8 CPUs',
                        'K1 MusePi Pro Linux interactive shell',
                        '~ #'):
            wait_for_console_pattern(self, pattern, panic)

        exec_command_and_wait_for_pattern(self, 'uname -a',
                                         'Linux (none) 7.3.7', panic)


if __name__ == '__main__':
    QemuSystemTest.main()
