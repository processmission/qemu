#!/usr/bin/env python3
#
# Zephyr functional tests for the STM32G474 machines
#
# SPDX-License-Identifier: GPL-2.0-or-later

from shutil import which

from qemu_test import Asset, QemuSystemTest
from qemu_test import exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern


class Stm32g474Zephyr(QemuSystemTest):

    ASSET_IMAGES = Asset(
        'https://github.com/processmission/qemu-machine-images/releases/'
        'download/v1.4.0/arm-stm32g474-v1.4.0.tar.zst',
        'e68a7361d964e5940adaa10db7d6df5c567bc0055650b5e5889319e8acb036e3')

    def _extract_images(self):
        if which('zstd') is None:
            self.skipTest('zstd not found in $PATH')
        archive = self.uncompress(self.ASSET_IMAGES)
        self.archive_extract(archive, format='tar')

    def _image(self, name):
        return self.scratch_file('images/' + name)

    def launch_firmware(self, machine, image):
        self.set_machine(machine)
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args(
            '-accel', 'tcg',
            '-kernel', self._image(image),
            '-display', 'none',
            '-monitor', 'none',
        )
        self.vm.launch()

    def wait_for_zephyr(self):
        return wait_for_console_pattern(
            self, '*** Booting Zephyr OS build 684c9e8f32e4 ***')

    def wait_for_zephyr_hello(self):
        hello = b'Hello World! ardep@2.0.0/stm32g474xx'
        output = self.wait_for_zephyr()

        if hello not in output:
            wait_for_console_pattern(self, hello.decode())

    def test_stm32g474_zephyr_boot(self):
        self._extract_images()
        self.launch_firmware('stm32g474', 'stm32g474-zephyr-hello.bin')
        self.wait_for_zephyr_hello()

    def test_ardep_v2_zephyr_boot(self):
        self._extract_images()
        self.launch_firmware('ardep-v2', 'stm32g474-zephyr-hello.bin')
        self.wait_for_zephyr_hello()

    def test_ardep_v2_uart(self):
        self._extract_images()
        self.launch_firmware('ardep-v2', 'ardep-v2-zephyr-uart.bin')
        self.wait_for_zephyr()
        wait_for_console_pattern(self, 'Enter a number:')
        exec_command_and_wait_for_pattern(
            self, '3', 'The square of your number: 9.000000')
        exec_command_and_wait_for_pattern(
            self, '4', 'The square of your number: 16.000000')

    def test_ardep_v2_mcuboot(self):
        self._extract_images()
        self.launch_firmware('ardep-v2', 'ardep-v2-mcuboot-led-flash.bin')
        wait_for_console_pattern(
            self, '*** Booting MCUboot ee39e2d694bd ***')
        wait_for_console_pattern(
            self, 'I: Bootloader chainload address offset: 0x18000')
        wait_for_console_pattern(
            self, 'I: Jumping to the first image slot')
        self.wait_for_zephyr()
        wait_for_console_pattern(self, 'LED sample')


if __name__ == '__main__':
    QemuSystemTest.main()
