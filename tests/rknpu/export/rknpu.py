# SPDX-License-Identifier: GPL-2.0-or-later
"""Interpret vendor RKNPU capture records."""

import json
import re
from export import (
    CORE_BASES,
    integer,
    kernel_events,
    memory_check,
    raw_file,
    require,
    save_data,
    spans,
)


def acquisition(source):
    records = [
        json.loads(line)
        for line in (source / "acquisition.jsonl").read_text().splitlines()
    ]
    require(
        records
        and records[0].get("format") == "rknpu-acquisition"
        and records[0].get("version") == 1,
        "unknown acquisition format",
    )
    require(records[-1].get("event") == "end", "incomplete acquisition")
    require(
        not any(r["event"] == "invalid" for r in records),
        "invalid acquisition",
    )
    buffers, live, submits, pending = {}, set(), [], []
    current = None
    for record in records:
        kind = record["event"]
        if kind == "allocate":
            identifier = record["buffer"]
            buffers[identifier] = record
            live.add(identifier)
        elif kind == "free":
            live.remove(record["buffer"])
            pending = [u for u in pending if u[0] != record["buffer"]]
        elif kind == "initial":
            identifier = record["buffer"]
            require(
                "initial" not in buffers[identifier]
                and record["size"] == buffers[identifier]["size"],
                "duplicate or incomplete initial snapshot",
            )
            buffers[identifier]["initial"] = raw_file(source, record)
        elif kind == "cache_sync":
            identifier = record["buffer"]
            size = buffers[identifier]["size"]
            offset = integer(
                record["offset"], 0, size - 1, "cache sync offset"
            )
            integer(record["size"], 1, size - offset, "cache sync size")
            require(
                record["flags"] in (1, 2, 3), "unknown cache sync direction"
            )
            require(
                record["after_submit"] == len(submits)
                and (not current or current["complete"]),
                "cache sync during an incomplete submission",
            )
            data = raw_file(source, record)
            if record["flags"] & 1:
                pending.append((identifier, offset, data))
                if current:
                    current["host_writes"].setdefault(identifier, []).append(
                        (offset, offset + len(data))
                    )
            if (
                record["flags"] & 2
                and current
                and identifier in current["live"]
            ):
                # A later CPU handoff must not become a hardware output check.
                overwritten = current["host_writes"].get(identifier, [])
                if not any(
                    offset < end and start < offset + len(data)
                    for start, end in overwritten
                ):
                    current["visible"].setdefault(identifier, []).append(
                        (offset, data)
                    )
        elif kind == "submit_begin":
            require(
                current is None or current["complete"],
                "overlapping submissions",
            )
            current = {
                "id": record["submit"],
                "domain": record["domain"],
                "core_mask": record["core_mask"],
                "before": {},
                "after": {},
                "live": {i for i in live if buffers[i]["fd"] == record["fd"]},
                "all_live": set(live),
                "complete": False,
                "updates": [
                    u for u in pending if buffers[u[0]]["fd"] == record["fd"]
                ],
                "visible": {},
                "host_writes": {},
            }
            submits.append(current)
            pending = [
                u for u in pending if buffers[u[0]]["fd"] != record["fd"]
            ]
        elif kind == "submit_end":
            require(
                current
                and record["submit"] == current["id"]
                and not current["complete"],
                "unpaired submit end",
            )
            current["result"] = record["result"]
            current["errno"] = record["errno"]
            current["complete"] = True
        elif kind == "snapshot":
            require(
                current and record["submit"] == current["id"],
                "orphan snapshot",
            )
            phase, identifier = record["phase"], record["buffer"]
            require(
                (phase == "after") == current["complete"], "snapshot order"
            )
            require(
                record["size"] == buffers[identifier]["size"],
                "partial snapshot",
            )
            current[phase][identifier] = raw_file(source, record)
    require(
        submits and len(submits) == records[-1]["submits"],
        "submit count mismatch",
    )
    for submit in submits:
        uncached = {i for i in submit["live"] if not buffers[i]["flags"] & 2}
        expected_after = uncached if submit.get("result") == 0 else set()
        require(
            submit["complete"]
            and uncached <= set(submit["before"])
            and expected_after <= set(submit["after"]),
            "incomplete snapshots",
        )
        require(
            all(
                "initial" in buffers[i]
                for i in submit["live"]
                if buffers[i]["flags"] & 2
            ),
            "missing initial cached image",
        )
    return buffers, submits


def submission_events(source, submits, session):
    failed = [s for s in submits if s["result"] != 0]
    require(
        not failed or failed == [submits[-1]],
        "only final submission may fail",
    )
    events = kernel_events(source, session, 124 if failed else 0)
    segments = [[] for _ in submits]
    prefix, seen = [], []
    current = reset_thread = None
    initial_reset = False
    for event in events:
        kind = event["event"]
        if kind == "marker":
            marker = re.fullmatch(
                r"rknpu-capture submit-(begin|end) (\d+)", event["text"]
            )
            if not marker:
                continue
            identifier = int(marker[2]) - 1
            if marker[1] == "begin":
                require(
                    initial_reset and current is None
                    and identifier == len(seen) and identifier < len(submits),
                    "submit marker order or initial reset missing",
                )
                seen.append(identifier)
                current = identifier
            else:
                require(current == identifier, "unpaired submit marker")
                current = None
        elif kind == "reset_begin":
            require(reset_thread is None, "overlapping resets")
            if initial_reset:
                require(
                    current is not None and submits[current]["result"],
                    "unexpected reset",
                )
                segments[current].append(event)
            reset_thread = event["thread"]
            reset_results = {"assert": [], "deassert": []}
        elif kind in ("assert", "deassert"):
            if (
                event["thread"] == reset_thread
                and "rknpu_soft_reset+" in event["text"]
            ):
                reset_results[kind].append(event["result"])
        elif kind == "reset_end":
            require(
                event["thread"] == reset_thread and event["result"] == 0
                and all(v == [0] * 6 for v in reset_results.values()),
                "reset did not assert and release all six NPU reset lines",
            )
            reset_thread = None
            initial_reset = True
        elif kind == "mmio":
            require(
                initial_reset and reset_thread is None,
                "MMIO before reset completion",
            )
            if current is None:
                # Context creation can query device IDs between submissions.
                require(
                    not event["write"] and event["offset"] in (0, 4),
                    "MMIO outside a submission",
                )
                (segments[seen[-1]] if seen else prefix).append(event)
            else:
                segments[current].append(event)
    require(
        initial_reset and reset_thread is None
        and current is None and len(seen) == len(submits),
        "incomplete reset or submission events",
    )
    return prefix, segments


def mmio_operations(events, submit=None):
    operations, cores, completed = [], set(), set()
    failed = submit is not None and submit["result"] != 0
    recovery = False
    for event in events:
        if event["event"] == "reset_begin":
            recovery = True
            continue
        require(not recovery, "NPU event after recovery reset")
        address, value, write = (
            event["address"], event["value"], event["write"]
        )
        core, offset = event["core"], event["offset"]
        if submit is None or (not write and offset in (0, 4)):
            require(
                not write and offset in (0, 4),
                "unassociated state-changing NPU event",
            )
            operations.append(
                {
                    "op": "check32",
                    "address": address,
                    "mask": 0xFFFFFFFF,
                    "value": value,
                    "label": f"core-{core}-version",
                }
            )
        elif write:
            if offset == 8 and value & 1:
                require(
                    submit["core_mask"] == 0
                    or submit["core_mask"] & (1 << core),
                    "hardware core disagrees with submission",
                )
                cores.add(core)
            operations.append(
                {"op": "write32", "address": address, "value": value}
            )
        elif failed and offset in (0x28, 0x2C, 0x3C):
            # TRM Part 1, pp. 1996-1997: interrupt bits 16:0 and
            # task-status bits 27:0 are defined; retain full raw values.
            operations.append(
                {
                    "op": "check32",
                    "address": address,
                    "mask": 0x1FFFF if offset in (0x28, 0x2C) else 0xFFFFFFF,
                    "value": value,
                    "label": (
                        f"submit-{submit['id']}-failure-"
                        f"core-{core}-{offset:x}"
                    ),
                }
            )
        elif offset == 0x28:
            # INT_STATUS has no read side effect. Failed polls do not constrain
            # model timing; the observed nonzero condition precedes INT_CLEAR.
            if value:
                operations.append(
                    {
                        "op": "wait32",
                        "address": address,
                        "mask": 0x1FFFF,
                        "value": value,
                    }
                )
                operations.append(
                    {
                        "op": "check32",
                        "address": address,
                        "mask": 0x1FFFF,
                        "value": value,
                        "label": f"submit-{submit['id']}-core-{core}-status",
                    }
                )
                completed.add(core)
        else:
            raise ValueError(f"read semantics need an adapter: {address:#x}")
    if submit is not None:
        require(
            cores,
            "no hardware start; driver rejection is outside hardware replay",
        )
        if failed:
            require(
                submit["errno"] == 110 and recovery,
                "failure needs verified timeout/reset",
            )
            require(
                len(cores) == 1,
                "multicore timeout needs per-core completion tracking",
            )
            status = [
                op
                for op in operations
                if op["op"] == "check32" and op["address"] % 0x10000 == 0x28
            ]
            require(
                status and all(not op["value"] & 0x1FFFF for op in status),
                "timeout with pending interrupts needs completion tracking",
            )
            # Observe the same absence of a completion condition. The duration
            # is a replay budget, independent of the board's wall-clock delay.
            split = next(
                i for i, op in enumerate(operations) if op["op"] == "check32"
            )
            operations[split:split] = [
                {
                    "op": "observe32",
                    "address": CORE_BASES[core] + 0x28,
                    "mask": 0x1FFFF,
                    "value": 0,
                    "condition": "not-equal",
                    "expected": "timeout",
                    "timeout_ms": 100,
                    "label": (
                        f"submit-{submit['id']}-completion-timeout-"
                        f"core-{core}"
                    ),
                }
                for core in sorted(cores)
            ]
        else:
            require(cores <= completed, "missing hardware completion")
    return cores, operations


def resolve_buffer(check, buffers, submit):
    if "buffer" in check:
        identifier = check["buffer"]
    else:
        candidates = [
            i for i in submit["live"] if buffers[i]["iova"] == check["iova"]
        ]
        require(
            len(candidates) == 1,
            "check IOVA does not identify one live buffer",
        )
        identifier = candidates[0]
    require(
        identifier in submit["live"], "check references an inactive buffer"
    )
    return identifier


def operations(source, destination, description, session):
    buffers, submits = acquisition(source)
    checks = list(description.get("checks", []))
    if description.get("sync_outputs"):
        checks.extend(
            {"submit": s["id"], "buffer": identifier,
             "spans": [[offset, len(data)] for offset, data in ranges]}
            for s in submits
            for identifier, ranges in s["visible"].items()
        )
    require(
        checks or any(s["result"] for s in submits),
        "no output checks provided",
    )
    prefix, segments = submission_events(source, submits, session)
    for item in checks + description.get("cpu_writes", []):
        integer(item["submit"], 1, len(submits), "check/update submission")
    operations = mmio_operations(prefix)[1]
    mapped, previous = set(), {}
    for submit, events in zip(submits, segments):
        live = submit["live"]
        for identifier in sorted(mapped - submit["all_live"]):
            entry = buffers[identifier]
            operations.append(
                {
                    "op": "unmap",
                    "space": entry["domain"],
                    "iova": entry["iova"],
                    "size": entry["size"],
                }
            )
        for identifier in sorted(live):
            entry = buffers[identifier]
            cached = entry["flags"] & 2
            data = (
                entry["initial"] if cached else submit["before"][identifier]
            )
            if identifier not in mapped:
                operations.extend(
                    [
                        {
                            "op": "map",
                            "space": entry["domain"],
                            "buffer": identifier,
                            "offset": 0,
                            "iova": entry["iova"],
                            "size": entry["size"],
                            "permissions": "rw",
                        },
                        {
                            "op": "write-memory",
                            "buffer": identifier,
                            "offset": 0,
                            "data": save_data(
                                destination, data, f"write-buf{identifier}",
                                dedup_zero=True,
                            ),
                        },
                    ]
                )
            elif not cached:
                covered = bytearray(len(data))
                for update in description.get("cpu_writes", []):
                    if update["submit"] != submit["id"]:
                        continue
                    if resolve_buffer(update, buffers, submit) != identifier:
                        continue
                    for offset, size in spans(update, len(data)):
                        operations.append(
                            {
                                "op": "write-memory",
                                "buffer": identifier,
                                "offset": offset,
                                "data": save_data(
                                    destination, data[offset : offset + size],
                                    f"write-buf{identifier}",
                                    dedup_zero=True,
                                ),
                            }
                        )
                        covered[offset : offset + size] = b"\1" * size
                require(
                    all(
                        a == b or changed
                        for a, b, changed in zip(
                            previous[identifier], data, covered
                        )
                    ),
                    f"submit {submit['id']} buffer {identifier}: "
                    "CPU changes need explicit cpu_writes ranges",
                )
        for identifier, offset, data in submit["updates"]:
            if identifier in live:
                operations.append(
                    {
                        "op": "write-memory",
                        "buffer": identifier,
                        "offset": offset,
                        "data": save_data(
                            destination, data, f"write-buf{identifier}",
                            dedup_zero=True,
                        ),
                    }
                )
        mapped = (mapped & submit["all_live"]) | live
        cores, mmio = mmio_operations(events, submit)
        operations.extend(
            {"op": "set-space", "core": core, "space": submit["domain"]}
            for core in sorted(cores)
        )
        operations.extend(mmio)
        for check in checks:
            if check["submit"] != submit["id"]:
                continue
            require(
                submit["result"] == 0,
                "failed submission has no safe output snapshot",
            )
            identifier = resolve_buffer(check, buffers, submit)
            if buffers[identifier]["flags"] & 2:
                snapshot = bytearray(buffers[identifier]["size"])
                visible = bytearray(len(snapshot))
                for offset, data in submit["visible"].get(identifier, []):
                    snapshot[offset : offset + len(data)] = data
                    visible[offset : offset + len(data)] = b"\1" * len(data)
                require(
                    all(
                        all(visible[offset : offset + size])
                        for offset, size in spans(check, len(snapshot))
                    ),
                    "cached output check has no FROM_DEVICE visibility record",
                )
            else:
                snapshot = submit["after"][identifier]
            operations.append(
                memory_check(destination, check, identifier, snapshot)
            )
        previous.update(submit["after"])
    used = {i for submit in submits for i in submit["live"]}
    return [
        {"id": i, "size": buffers[i]["size"]} for i in sorted(used)
    ], operations
