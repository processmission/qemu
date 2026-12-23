#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Collect a workload's memory and actual NPU driver events."""

import argparse
from datetime import datetime, timezone
import fcntl
import json
import math
import os
from pathlib import Path
import platform
import signal
import struct
import subprocess
import uuid

import probes


def device_path(driver):
    if driver == "rocket":
        candidates = list(Path("/dev/accel").glob("accel*"))
        if len(candidates) != 1:
            raise ValueError("expected one accelerator node; use --device")
        return candidates[0]
    candidates = []
    for node in Path("/sys/class/drm").glob("renderD*"):
        if (node / "device/driver").resolve().name == "RKNPU":
            candidates.append(Path("/dev/dri") / node.name)
    if len(candidates) != 1:
        raise ValueError("expected one vendor RKNPU render node; use --device")
    return candidates[0]


def capture(args):
    command = args.command
    if command and command[0] == "--":
        command = command[1:]
    if not command:
        raise ValueError("provide a workload command after --")
    tracefs = Path("/sys/kernel/tracing")
    driver = args.driver
    if not (tracefs / "events/rwmmio/rwmmio_write/enable").exists():
        raise ValueError("kernel needs CONFIG_TRACE_MMIO_ACCESS")
    if not (tracefs / "kprobe_events").exists():
        raise ValueError("kernel needs CONFIG_KPROBE_EVENTS")
    device = (args.device or device_path(driver)).resolve()
    preload = args.preload.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    instance = tracefs / "instances" / ("rknpu-" + uuid.uuid4().hex[:12])
    instance.mkdir()
    metadata = {
        "format": "rknpu-capture-session",
        "version": 1,
        "started_at": datetime.now(timezone.utc).isoformat(),
        "command": command,
        "cwd": os.getcwd(),
        "device": str(device),
        "driver": driver,
        "kernel": platform.release(),
    }
    result = 125
    process = None
    registered, power = [], []

    def write(name, value):
        (instance / name).write_text(str(value) + "\n")

    def interrupted(signum, _frame):
        raise InterruptedError(f"capture interrupted by signal {signum}")

    previous_handlers = {
        s: signal.signal(s, interrupted)
        for s in (signal.SIGINT, signal.SIGTERM)
    }
    try:
        write("tracing_on", 0)
        write("buffer_size_kb", args.buffer_kb)
        write("trace_clock", "global")
        write("options/record-tgid", 1)
        metadata["mmio_maps"] = probes.setup(instance, driver, registered)
        metadata["probes"] = registered
        metadata["driver_version"] = (
            Path("/sys/kernel/debug/rknpu/version").read_text().strip()
            if driver == "rknpu" else f"rocket (Linux {metadata['kernel']})"
        )
        metadata["hardware"] = (
            Path("/proc/device-tree/model").read_bytes().rstrip(b"\0").decode()
        )
        write("tracing_on", 1)
        write("trace_marker", "mfcp371 begin")
        if driver == "rknpu":
            with device.open("r+b", buffering=0) as fd:
                # DRM_IOWR(0x40, struct rknpu_action), RKNPU_ACT_RESET = 6.
                fcntl.ioctl(fd, 0xC0086440, struct.pack("=II", 6, 0))
        else:
            for base in probes.BASES:
                node = Path(f"/sys/bus/platform/devices/{base:x}.npu")
                compatible = (node / "of_node/compatible").read_bytes()
                if b"rockchip,rk3588-rknn-core\0" not in compatible:
                    raise ValueError("reset requires RK3588 NPU cores")
                control = node / "power/control"
                power.append((control, control.read_text()))
                control.write_text("on\n")
                status = (node / "power/runtime_status").read_text().strip()
                if status != "active":
                    raise ValueError("NPU core did not power on")
            subprocess.run(
                [str(Path(__file__).with_name("reset-rk3588").resolve())],
                check=True, timeout=5,
            )
            for core in range(3):
                write("trace_marker", f"mfcp371 reset core={core}")
        environment = dict(os.environ)
        environment.update(
            MFCP_CAPTURE_DIR=str(output),
            MFCP_NPU_DEVICE=str(device),
            MFCP_TRACE_MARKER=str(instance / "trace_marker"),
        )
        environment["LD_PRELOAD"] = str(preload) + (
            ":" + environment["LD_PRELOAD"]
            if environment.get("LD_PRELOAD")
            else ""
        )
        with (output / "run.log").open("wb") as log:
            process = subprocess.Popen(
                command,
                env=environment,
                stdout=log,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )
            result = process.wait(timeout=args.timeout)
        if result == 0 and not (output / "acquisition.jsonl").is_file():
            result = 125
            raise ValueError("workload completed without captured ioctl calls")
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        result = 125
        metadata["error"] = str(error)
    finally:
        errors = []

        def cleanup(action):
            try:
                action()
            except OSError as error:
                errors.append(str(error))

        def stop_workload():
            if process and process.poll() is None:
                os.killpg(process.pid, signal.SIGTERM)
                try:
                    process.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
                    process.wait()

        # Finish cleanup even if one tracefs operation fails. An incomplete
        # recording retains diagnostics and cannot be exported as a success.
        for signum in previous_handlers:
            signal.signal(signum, signal.SIG_IGN)
        cleanup(stop_workload)
        cleanup(lambda: write("trace_marker", f"mfcp371 end result={result}"))
        cleanup(lambda: write("tracing_on", 0))
        cleanup(
            lambda: (output / "kernel-trace.txt").write_text(
                (instance / "trace").read_text()
            )
        )
        for cpu in (instance / "per_cpu").glob("cpu*"):
            cleanup(
                lambda: (output / f"{cpu.name}-trace-stats.txt").write_text(
                    (cpu / "stats").read_text()
                )
            )
        cleanup(lambda: write("events/enable", 0))
        cleanup(lambda: (output / "kprobe-profile.txt").write_text(
            probes.profile(registered)
        ))
        cleanup(instance.rmdir)
        for event in reversed(registered):
            cleanup(lambda: probes.dynamic_event(f"-:{event}"))
        for control, value in reversed(power):
            cleanup(lambda: control.write_text(value))
        for signum, handler in previous_handlers.items():
            signal.signal(signum, handler)
        if errors:
            metadata["cleanup_errors"] = errors
            result = 125
        metadata.update(
            finished_at=datetime.now(timezone.utc).isoformat(),
            exit_status=result,
        )
        (output / "session.json").write_text(
            json.dumps(metadata, indent=2) + "\n"
        )
    print(f"Capture saved to {output}; workload exit status {result}")
    return 0 if result == 0 else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument(
        "--driver", choices=("rknpu", "rocket"), default="rknpu"
    )
    parser.add_argument("--preload", type=Path, required=True)
    parser.add_argument("--device", type=Path)
    parser.add_argument("--timeout", type=float, default=60)
    parser.add_argument("--buffer-kb", type=int, default=16384)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if (
        not math.isfinite(args.timeout)
        or args.timeout <= 0
        or args.buffer_kb <= 0
    ):
        parser.error("timeout and buffer size must be positive")
    try:
        with open("/run/lock/rknpu-capture.lock", "w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return capture(args)
    except (ValueError, OSError) as error:
        parser.exit(1, f"capture failed: {error}\n")


if __name__ == "__main__":
    raise SystemExit(main())
