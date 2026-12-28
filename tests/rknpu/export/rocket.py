# SPDX-License-Identifier: GPL-2.0-or-later
"""Interpret Rocket ownership events and asynchronous hardware execution."""

import json
import re
from export import (
    integer,
    kernel_events,
    memory_check,
    raw_file,
    require,
    save_data,
    spans,
)


def associate_fences(events):
    """Attach returned fences to run events, before processing early IRQs."""
    pending = {}
    for event in events:
        thread = event["thread"]
        if event["event"] == "run":
            pending[thread] = event
        elif event["event"] == "return":
            pending.pop(thread)["fence"] = event["fence"]
    require(not pending, "incomplete scheduler events")


def operations(source, destination, description, session):
    records = [
        json.loads(line)
        for line in (source / "acquisition.jsonl").read_text().splitlines()
    ]
    require(
        records
        and records[0].get("format") == "rocket-acquisition"
        and records[0].get("version") == 1,
        "unknown Rocket capture",
    )
    require(records[-1].get("event") == "end", "incomplete Rocket capture")
    require(
        not any(r["event"] == "invalid" for r in records), "invalid capture"
    )
    calls, returns = {}, {}
    submissions = []
    for record in records[1:-1]:
        table = calls if record["event"] == "call" else returns
        table[record["seq"]] = record
        if record["event"] == "call" and record["op"] == "submit":
            submissions.append(record)
            record["submit"] = len(submissions)
            record["accepted"] = []
    require(calls.keys() == returns.keys(), "incomplete calls")
    require(
        all(r["result"] == 0 for r in returns.values()),
        "failed Rocket calls need error-state capture",
    )
    checks = [dict(check) for check in description.get("checks", [])]
    require(checks, "no output checks")
    require(
        all(1 <= c["submit"] <= len(submissions) for c in checks),
        "invalid check submission",
    )
    for check in checks:
        if "output" in check:
            require("buffer" not in check and "iova" not in check,
                    "select a job output or a buffer")
            jobs = submissions[check["submit"] - 1]["jobs"]
            job = integer(check.get("job", 0), 0, len(jobs) - 1, "job index")
            outputs = jobs[job]["outputs"]
            output = integer(check["output"], 0, len(outputs) - 1, "output index")
            check["buffer"] = outputs[output]
    events = kernel_events(source, session, 0)
    associate_fences(events)
    buffers, live, spaces, jobs, active = {}, set(), {}, {}, {}
    prepared, written = {}, set()
    reset, seen, checked = set(), set(), set()
    result = []
    current = None
    running, fences, registers = {}, {}, {}

    def done(identifier):
        job = jobs[identifier]
        require(
            not job["done"] and job["next_task"] == len(job["tasks"]),
            "unfinished job",
        )
        job["done"] = True
        for core in list(active):
            if active[core] == identifier:
                del active[core]

    def snapshot(record, identifier):
        data = raw_file(source, record["data"])
        require(
            len(data) == buffers[identifier]["size"],
            "incomplete buffer snapshot",
        )
        return data

    def write_memory(identifier, data, offset=0):
        result.append(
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

    def unmap(identifier):
        b = buffers[identifier]
        require(
            not any(
                not j["done"] and identifier in j["buffers"]
                for j in jobs.values()
            ),
            "free of in-flight buffer",
        )
        result.append(
            {
                "op": "unmap",
                "space": b["space"],
                "iova": b["iova"],
                "size": b["size"],
            }
        )
        live.remove(identifier)

    for event in events:
        kind, thread = event["event"], event["thread"]
        marker = (
            re.fullmatch(r"rocket-capture (begin|end) (\d+)", event["text"])
            if kind == "marker" else None
        )
        if marker:
            phase, seq = marker[1], int(marker[2])
            call, ret = calls[seq], returns[seq]
            op = call["op"]
            if phase == "begin":
                require(
                    current is None and seq not in seen, "overlapping calls"
                )
                current = seq
                submit_thread = thread
                seen.add(seq)
                if op == "fini":
                    identifier = call["buffer"]
                    require(
                        not any(
                            not j["done"] and identifier in j["buffers"]
                            for j in jobs.values()
                        ),
                        "FINI of busy buffer",
                    )
                    data = snapshot(call, identifier)
                    if identifier not in written:
                        write_memory(identifier, data)
                    else:
                        before = prepared[identifier]
                        updates = [
                            u
                            for u in description.get("cpu_writes", [])
                            if u.get("sequence") == seq
                            and (
                                u.get("buffer") == identifier
                                or u.get("iova")
                                == buffers[identifier]["iova"]
                            )
                        ]
                        covered = bytearray(len(data))
                        for update in updates:
                            for offset, size in spans(update, len(data)):
                                write_memory(
                                    identifier,
                                    data[offset : offset + size],
                                    offset,
                                )
                                covered[offset : offset + size] = b"\1" * size
                        require(
                            all(
                                a == b or c
                                for a, b, c in zip(before, data, covered)
                            ),
                            "CPU changes to NPU output need cpu_writes ranges",
                        )
                    prepared.pop(identifier, None)
                continue
            require(current == seq, "unpaired call marker")
            if op == "create":
                identifier = ret["buffer"]
                space = spaces.setdefault(call["fd"], len(buffers))
                buffers[identifier] = dict(ret, space=space, fd=call["fd"])
                live.add(identifier)
                result.append(
                    {
                        "op": "map",
                        "space": space,
                        "buffer": identifier,
                        "offset": 0,
                        "iova": ret["iova"],
                        "size": ret["size"],
                        "permissions": "rw",
                    }
                )
                write_memory(identifier, snapshot(ret, identifier))
            elif op == "submit":
                require(
                    len(call["accepted"]) == len(call["jobs"]),
                    "job not accepted",
                )
            elif op == "prep":
                identifier = call["buffer"]
                writers = [
                    j for j in jobs.values() if identifier in j["outputs"]
                ]
                require(
                    all(j["done"] for j in writers),
                    "PREP before hardware completion",
                )
                data = snapshot(ret, identifier)
                prepared[identifier] = data
                if writers:
                    latest = writers[-1]["submit"]
                    for i, check in enumerate(checks):
                        matches = (
                            check.get("buffer") == identifier
                            or check.get("iova")
                            == buffers[identifier]["iova"]
                        )
                        if (
                            i in checked
                            or check["submit"] != latest
                            or not matches
                        ):
                            continue
                        result.append(
                            memory_check(destination, check, identifier, data)
                        )
                        checked.add(i)
            elif op == "close":
                unmap(call["buffer"])
            elif op == "context-close":
                for identifier in list(live):
                    if buffers[identifier]["fd"] == call["fd"]:
                        unmap(identifier)
                spaces.pop(call["fd"], None)
            current = None
            continue
        if kind == "marker":
            reset_marker = re.fullmatch(
                r"mfcp371 reset core=(\d+)", event["text"]
            )
            if reset_marker:
                require(not jobs, "reset during jobs")
                reset.add(int(reset_marker[1]))
        elif kind == "recovery":
            raise ValueError("Rocket recovery needs error-state export")
        elif kind == "run":
            identifier, fence = event["job"], event["fence"]
            require(0 < fence < 2**64 - 4095, "job did not return a fence")
            fences[fence] = identifier
            running[thread] = identifier
        elif kind == "return":
            del running[thread]
        elif kind == "fence":
            if event["fence"] in fences:
                done(fences.pop(event["fence"]))
        elif kind == "queue":
            # Other DRM devices also use this scheduler entry point.
            if (
                current is None or calls[current]["op"] != "submit"
                or thread != submit_thread
            ):
                continue
            call = calls[current]
            index = len(call["accepted"])
            require(index < len(call["jobs"]), "extra kernel job")
            job = call["jobs"][index]
            referenced = set(job["inputs"] + job["outputs"])
            require(referenced <= live, "job references inactive memory")
            require(event["job"] not in jobs, "duplicate kernel job")
            jobs[event["job"]] = dict(
                job,
                buffers=referenced,
                done=False,
                next_task=0,
                submit=call["submit"],
                space=spaces[call["fd"]],
            )
            call["accepted"].append(event["job"])
            written.update(job["outputs"])
        elif kind == "mmio":
            core, offset, value = (
                event["core"],
                event["offset"],
                event["value"],
            )
            address = event["address"]
            if event["write"]:
                if offset == 0x10 and value == 1:
                    identifier = running.get(thread, active.get(core))
                    require(
                        core in reset and identifier in jobs,
                        "task lacks reset/job",
                    )
                    require(
                        core not in active or active[core] == identifier,
                        "overlapping jobs on one core",
                    )
                    job = jobs[identifier]
                    require(
                        not job["done"]
                        and job["next_task"] < len(job["tasks"]),
                        "extra hardware task",
                    )
                    active[core] = identifier
                    registers[core] = {}
                    result.append({
                        "op": "set-space", "core": core,
                        "space": job["space"],
                    })
                require(core in active, "write outside hardware task")
                registers[core][offset] = value
                if offset == 8 and value & 1:
                    job = jobs[active[core]]
                    task = job["tasks"][job["next_task"]]
                    require(
                        registers[core].get(0x10) == task["address"]
                        and registers[core].get(0x14)
                        == (task["count"] + 1) // 2 - 1,
                        "hardware task differs from submit",
                    )
                    job["next_task"] += 1
                result.append(
                    {"op": "write32", "address": address, "value": value}
                )
            elif offset in (0, 4):
                result.append(
                    {
                        "op": "check32",
                        "address": address,
                        "value": value,
                        "mask": 0xFFFFFFFF,
                    }
                )
            elif offset in (0x28, 0x2C) and core in active:
                if value:
                    for op in ("wait32", "check32"):
                        result.append(
                            {
                                "op": op,
                                "address": address,
                                "value": value,
                                "mask": 0x1FFFF,
                            }
                        )
            else:
                require(False, f"unsupported read semantics at {address:#x}")
    require(
        current is None and seen == calls.keys(), "incomplete call markers"
    )
    require(
        jobs and all(j["done"] for j in jobs.values()),
        "incomplete hardware jobs",
    )
    require(not running and not fences, "incomplete scheduler events")
    require(
        len(checked) == len(checks),
        "output check lacks completed PREP readback",
    )
    return [{"id": i, "size": b["size"]} for i, b in buffers.items()], result
