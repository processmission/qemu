#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Export hardware captures to the common RKNPU trace format."""

import argparse
import hashlib
import json
import re
from pathlib import Path

FORMAT = "rk3588-npu-trace"
VERSION = 1
CORE_BASES = (0xFDAB0000, 0xFDAC0000, 0xFDAD0000)
MMUS = ((0xFDAB9000, 0xFDABA000), (0xFDACA000,), (0xFDADA000,))


def require(condition, message):
    if not condition:
        raise ValueError(message)


def integer(value, low, high, name):
    require(
        type(value) is int and low <= value <= high,
        f"invalid {name}: {value!r}",
    )
    return value


def slug(text):
    value = re.sub(r"[^a-z0-9._-]+", "-", text.lower()).strip("-.")
    return value or "data"


def save_data(root, data, name, dedup_zero=False):
    digest = hashlib.sha256(data).hexdigest()
    stem = f"zero-{len(data)}" if dedup_zero and not any(data) else slug(name)
    (root / "data").mkdir(exist_ok=True)
    index = 1
    while True:
        filename = f"{stem}.bin" if index == 1 else f"{stem}-{index}.bin"
        path = Path("data") / filename
        destination = root / path
        if not destination.exists():
            destination.write_bytes(data)
            break
        if destination.read_bytes() == data:
            break
        index += 1
    return {"file": str(path), "size": len(data), "sha256": digest}


def spans(entry, size):
    result = entry["spans"]
    require(isinstance(result, list) and result, "empty comparison spans")
    for offset, length in result:
        integer(offset, 0, size - 1, "span offset")
        integer(length, 1, size - offset, "span length")
    return result


def memory_check(destination, check, identifier, snapshot):
    ranges = spans(check, len(snapshot))
    data = b"".join(snapshot[offset : offset + size] for offset, size in ranges)
    label = check.get("label", f"submit-{check['submit']}-buffer-{identifier}")
    op = {
        "op": "check-memory",
        "buffer": identifier,
        "spans": ranges,
        "data": save_data(destination, data, f"expected-{label}"),
        "compare": check.get("compare", {}),
        "label": label,
    }
    if "tensor" in check:
        op["tensor"] = check["tensor"]
    return op


def mmio_address(address):
    integer(address, CORE_BASES[0], CORE_BASES[-1] + 0xFFFF, "MMIO address")
    require(address % 4 == 0, "unaligned MMIO access")
    # IOMMU setup is represented by mapping operations, not recorded MMIO.
    require(
        all(
            not base <= address < base + 0x100
            for group in MMUS
            for base in group
        ),
        "use mapping operations for IOMMU configuration",
    )
    return address


def raw_file(source, entry):
    name = entry["file"]
    require(Path(name).name == name, "invalid raw snapshot path")
    data = (source / name).read_bytes()
    require(len(data) == entry["size"], f"raw snapshot size mismatch: {name}")
    return data


def kernel_events(source, session, status):
    """Parse tracefs records once into fields used by the driver adapter."""
    require(session["exit_status"] == status, "workload failed")
    kernel = (source / "kernel-trace.txt").read_text()
    counts = re.search(
        r"entries-in-buffer/entries-written: (\d+)/(\d+)\s+#P:(\d+)", kernel
    )
    require(counts and counts[1] == counts[2], "incomplete trace buffer")
    stats = list(source.glob("cpu*-trace-stats.txt"))
    require(len(stats) == int(counts[3]), "missing per-CPU loss accounting")
    for path in stats:
        values = dict(re.findall(r"^([\w ]+): (\d+)$", path.read_text(), re.M))
        for field in ("overrun", "commit overrun", "dropped events"):
            require(
                int(values[field]) == 0,
                f"trace loss: {path.name} {field}",
            )
    require(
        kernel.count("mfcp371 begin") == 1
        and kernel.count(f"mfcp371 end result={status}") == 1,
        "capture boundary missing",
    )
    profile = (source / "kprobe-profile.txt").read_text().splitlines()
    expected = {event.split("/")[1] for event in session["probes"]}
    require(
        {line.split()[0] for line in profile} == expected
        and all(int(line.split()[-1]) == 0 for line in profile),
        "missing probe accounting or missed kretprobe events",
    )
    events = []
    for line in kernel.splitlines():
        match = re.search(
            r"-(\d+)\s+\([^)]*\)\s+\[\d+\].*?"
            r"\d+\.\d+: (\w+): (.*)$", line
        )
        if not match:
            continue
        thread, kind, text = match.groups()
        event = {
            "event": kind.removeprefix("capture_"),
            "thread": int(thread), "text": text,
        }
        if kind == "tracing_mark_write":
            event["event"] = "marker"
        else:
            event.update((k, int(v, 0)) for k, v in re.findall(
                r"(\w+)=(0x[0-9a-f]+|-?\d+)", text
            ))
        if kind in ("rwmmio_write", "rwmmio_post_read"):
            require(event["width"] == 32, "expected 32-bit NPU MMIO")
            maps = [
                m for m in session["mmio_maps"]
                if m[0] <= event["addr"] < m[1]
            ]
            require(len(maps) == 1, "unknown MMIO mapping")
            start, _, physical = maps[0]
            address = mmio_address(physical + event["addr"] - start)
            core, offset = divmod(address - CORE_BASES[0], 0x10000)
            event = {
                "event": "mmio", "thread": int(thread),
                "address": address, "core": core, "offset": offset,
                "value": event["val"], "write": kind == "rwmmio_write",
            }
        events.append(event)
    return events


def export(source, destination, description):
    import rknpu
    import rocket

    session = json.loads((source / "session.json").read_text())
    driver = session["driver"]
    require(driver in ("rknpu", "rocket"), "unsupported capture driver")
    require(
        description.get("version") == 1, "unknown check description version"
    )
    destination.mkdir(parents=True, exist_ok=False)
    adapter = rknpu if driver == "rknpu" else rocket
    buffers, operations = adapter.operations(
        source, destination, description, session
    )
    provenance = dict(description.get("provenance", {}))
    provenance["hardware"] = session["hardware"]
    provenance["captured_at"] = session["started_at"]
    provenance["driver"] = session["driver_version"]
    trace = {
        "format": FORMAT,
        "version": VERSION,
        "initial_state": "reset",
        "buffers": buffers,
        "operations": operations,
        "provenance": provenance,
    }
    (destination / "trace.json").write_text(
        json.dumps(trace, indent=2) + "\n"
    )
    return trace


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--checks", type=Path, required=True)
    args = parser.parse_args()
    try:
        trace = export(
            args.source, args.destination, json.loads(args.checks.read_text())
        )
        print(
            f"Exported {len(trace['buffers'])} buffers, "
            f"{len(trace['operations'])} operations"
        )
    except (ValueError, OSError, KeyError, TypeError, IndexError) as error:
        parser.exit(1, f"export failed: {error}\n")


if __name__ == "__main__":
    main()
