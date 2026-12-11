/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Reset the RK3588 NPU A/H interfaces while capture holds runtime power on. */
#include <err.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

int main(void)
{
    /* Linux rst-rk3588.c: SRST_A_RKNN[0-2], SRST_H_RKNN[0-2]. */
    const unsigned int indices[] = { 30, 27, 28 };
    const uint32_t masks[] = { (1 << 6) | (1 << 8), 5, 5 };
    /* Volatile preserves individual MMIO accesses to the mapped CRU. */
    volatile uint32_t *cru;
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    int failed = 0;

    if (fd < 0) {
        err(1, "open /dev/mem");
    }
    cru = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0xfd7c0000);
    if (cru == MAP_FAILED) {
        err(1, "map RK3588 CRU");
    }
    for (unsigned int core = 0; core < 3; core++) {
        unsigned int word = 0xa00 / 4 + indices[core];
        uint32_t mask = masks[core];

        /* Upper bits are write enables: other reset lines stay unchanged. */
        cru[word] = (mask << 16) | mask;
        __asm__ volatile("dsb sy" : : : "memory");
        failed |= (cru[word] & mask) != mask;
        usleep(10);
        cru[word] = mask << 16;
        __asm__ volatile("dsb sy" : : : "memory");
        failed |= (cru[word] & mask) != 0;
    }
    munmap((void *)cru, 4096);
    close(fd);
    if (failed) {
        errx(1, "NPU reset readback failed");
    }
    return 0;
}
