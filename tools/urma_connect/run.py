#!/usr/bin/env python3
"""Launch local Host-only URMA probes, without importing torch or DeepEP operators."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import time


def read_events(path):
    events = []
    for line in path.read_text(errors="replace").splitlines():
        try:
            value = json.loads(line)
        except ValueError:
            continue
        if isinstance(value, dict) and value.get("event") in {"stage", "peer", "result"}:
            events.append(value)
    return events


def stop_workers(workers):
    # Each worker owns a new process group. Never match/kill unrelated processes.
    for worker in workers:
        if worker.poll() is None:
            try:
                os.killpg(worker.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
    deadline = time.monotonic() + 5
    for worker in workers:
        try:
            worker.wait(timeout=max(0, deadline - time.monotonic()))
        except subprocess.TimeoutExpired:
            try:
                os.killpg(worker.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            worker.wait(timeout=5)


def run(binary, devices, output, port, timeout, heap_mib):
    binary = binary.resolve(strict=True)
    output.mkdir(parents=True, exist_ok=False)
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", port))
    endpoint = f"tcp://127.0.0.1:{port}"
    workers, streams = [], []
    expired = False
    try:
        for rank, device in enumerate(devices):
            out = (output / f"rank{rank}.stdout").open("wb")
            err = (output / f"rank{rank}.stderr").open("wb")
            streams.extend((out, err))
            workers.append(subprocess.Popen(
                [str(binary), str(rank), str(len(devices)), str(device), endpoint, str(timeout), str(heap_mib)],
                stdout=out, stderr=err, start_new_session=True,
            ))
        # Include collective finalization in the same bounded attempt.
        deadline = time.monotonic() + timeout + 30
        while any(worker.poll() is None for worker in workers):
            if time.monotonic() >= deadline:
                expired = True
                break
            time.sleep(0.1)
    finally:
        stop_workers(workers)
        for stream in streams:
            stream.close()

    ranks = []
    for rank, (device, worker) in enumerate(zip(devices, workers)):
        events = read_events(output / f"rank{rank}.stdout")
        results = [value for value in events if value["event"] == "result"]
        peers = [value for value in events if value["event"] == "peer"]
        result = results[-1] if results else None
        expected_peers = set(range(len(devices))) - {rank}
        routes_ok = len(peers) == len(expected_peers) and {
            value.get("peer") for value in peers if value.get("rank") == rank and value.get("verified") is True
        } == expected_peers
        passed = worker.returncode == 0 and len(results) == 1 and routes_ok and (
            result.get("rank") == rank and result.get("device") == device and
            result.get("world") == len(devices) and result.get("passed") is True and
            result.get("verified_peers") == len(expected_peers) and
            result.get("shmem_initialized") is True and
            all(result.get(key) == 0 for key in ("finalize_status", "reset_status", "acl_finalize_status"))
        )
        ranks.append({"rank": rank, "device": device, "exit_code": worker.returncode,
                      "passed": passed, "last_event": events[-1] if events else None})
    summary = {"passed": not expired and len(ranks) == len(devices) and all(r["passed"] for r in ranks),
               "mode": "host_connection_only", "world": len(devices), "endpoint": endpoint,
               "qp_per_peer": 1, "shared_jetty": False, "heap_mib": heap_mib,
               "timeout": expired, "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
               "ranks": ranks}
    (output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True, help="new directory for this attempt")
    parser.add_argument("--devices", default=",".join(map(str, range(16))))
    parser.add_argument("--port", type=int, default=19291)
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--heap-mib", type=int, default=32)
    args = parser.parse_args()
    try:
        devices = [int(value) for value in args.devices.split(",")]
    except ValueError:
        parser.error("devices must be comma-separated integer IDs")
    if not 2 <= len(devices) <= 16 or len(set(devices)) != len(devices) or any(d < 0 or d > 15 for d in devices):
        parser.error("select 2..16 distinct local devices in 0..15")
    if not 1024 <= args.port <= 65535 or not 1 <= args.timeout <= 300 or not 2 <= args.heap_mib <= 1024:
        parser.error("invalid port, timeout (1..300 s), or heap size (2..1024 MiB)")
    summary = run(args.binary, devices, args.output, args.port, args.timeout, args.heap_mib)
    print(json.dumps(summary), flush=True)
    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
