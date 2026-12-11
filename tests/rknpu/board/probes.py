# SPDX-License-Identifier: GPL-2.0-or-later
"""Trace driver calls and MMIO using existing kernel tracing facilities."""

import os
from pathlib import Path
import re


TRACEFS = Path("/sys/kernel/tracing")
BASES = (0xfdab0000, 0xfdac0000, 0xfdad0000)


def dynamic_event(definition):
    fd = os.open(TRACEFS / "kprobe_events", os.O_WRONLY | os.O_APPEND)
    try:
        os.write(fd, (definition + "\n").encode())
    finally:
        os.close(fd)


def mappings(driver):
    sizes = {base: 0x10000 for base in BASES} if driver == "rknpu" else {
        base + offset: 0x1000
        for base in BASES for offset in (0, 0x1000, 0x3000)
    }
    result = []
    for line in Path("/proc/vmallocinfo").read_text().splitlines():
        match = re.search(
            r"^(0x[0-9a-f]+)-(0x[0-9a-f]+).*phys=(0x[0-9a-f]+)", line
        )
        if match:
            start, end, physical = (int(v, 16) for v in match.groups())
            if physical in sizes and end - start >= sizes[physical]:
                result.append([start, start + sizes[physical], physical])
    if sorted(m[2] for m in result) != sorted(sizes):
        raise ValueError("cannot identify the driver's NPU MMIO mappings")
    return result


def definitions(driver):
    if driver == "rknpu":
        return (
            ("p", "reset_begin", "rknpu_soft_reset"),
            ("r64", "reset_end", "rknpu_soft_reset result=$retval:s32"),
            ("r64", "assert", "reset_control_assert result=$retval:s32"),
            ("r64", "deassert", "reset_control_deassert result=$retval:s32"),
        )
    return (
        ("p", "queue", "drm_sched_entity_push_job job=%x0:x64"),
        ("p", "run", "rocket:rocket_job_run job=%x0:x64"),
        ("r64", "return", "rocket:rocket_job_run fence=$retval:x64"),
        ("p", "fence", "dma_fence_signal fence=%x0:x64"),
        ("p", "recovery", "rocket:rocket_core_reset"),
    )


def setup(instance, driver, registered):
    mmio_maps = mappings(driver)
    group = instance.name.replace("-", "_")
    for kind, name, target in definitions(driver):
        event = f"{group}/capture_{name}"
        dynamic_event(f"{kind}:{event} {target}")
        registered.append(event)
    filt = " || ".join(
        f"(addr >= {start} && addr < {end})" for start, end, _ in mmio_maps
    )
    for name in ("rwmmio_write", "rwmmio_post_read"):
        event = instance / "events/rwmmio" / name
        (event / "filter").write_text(filt)
        (event / "enable").write_text("1")
    (instance / "events" / group / "enable").write_text("1")
    return mmio_maps


def profile(registered):
    names = {event.split("/")[1] for event in registered}
    return "".join(
        line + "\n"
        for line in (TRACEFS / "kprobe_profile").read_text().splitlines()
        if line.split() and line.split()[0].split("/")[-1] in names
    )
