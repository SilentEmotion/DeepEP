"""Exercise connection-only lifecycle and process cleanup without CANN or devices."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("urma_launcher", ROOT / "tools/urma_connect/run.py")
launcher = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(launcher)


@pytest.fixture(scope="module")
def probe(tmp_path_factory):
    compiler = shutil.which("g++")
    if compiler is None:
        pytest.skip("requires a Host C++ compiler")
    binary = tmp_path_factory.mktemp("urma-native") / "probe"
    subprocess.run([
        compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-rdynamic",
        "-I" + str(ROOT / "tests/runtime/stubs"),
        str(ROOT / "tools/urma_connect/main.cpp"),
        str(ROOT / "tests/runtime/urma_connect_mock.cpp"), "-ldl", "-o", str(binary),
    ], check=True, capture_output=True, text=True, timeout=60)
    return binary


@pytest.mark.parametrize("fault", [None, "set_device", "shmem_init", "mte_only", "route_query", "shmem_finalize"])
def test_native_lifecycle(probe, fault):
    env = {key: value for key, value in os.environ.items() if key != "URMA_MOCK_FAILURE"}
    if fault:
        env["URMA_MOCK_FAILURE"] = fault
    completed = subprocess.run([str(probe), "0", "2", "0", "tcp://127.0.0.1:19291", "1", "32"],
                               env=env, capture_output=True, text=True, timeout=5)
    events = [json.loads(line) for line in completed.stdout.splitlines()]
    result = events[-1]
    assert result["passed"] == (fault is None)
    assert completed.returncode == (0 if fault is None else 1)
    calls = [value["name"] for value in events if value["event"] == "mock_call"]
    expected = ["acl_init", "set_device"]
    if fault != "set_device":
        expected += ["shmem_init"]
        if fault != "shmem_init":
            expected += ["shmem_finalize"]
        expected += ["reset_device"]
    expected += ["acl_finalize"]
    assert calls == expected


@pytest.mark.parametrize("fault", [None, "mte_only", "hang"])
def test_launcher_requires_every_peer_and_cleans_timeout(probe, tmp_path, monkeypatch, fault):
    if fault:
        monkeypatch.setenv("URMA_MOCK_FAILURE", fault)
    else:
        monkeypatch.delenv("URMA_MOCK_FAILURE", raising=False)
    # Advance only the launcher's overall deadline; SDK doubles do not use time.
    if fault == "hang":
        clock = iter([0, 1000])
        monkeypatch.setattr(launcher.time, "monotonic", lambda: next(clock, 1000))
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]
    result = launcher.run(probe, [0, 1], tmp_path / "run", port, 1, 32)
    assert result["passed"] == (fault is None)
    assert len(result["ranks"]) == 2
    assert all(rank["exit_code"] is not None for rank in result["ranks"])
    assert result["timeout"] == (fault == "hang")
    assert json.loads((tmp_path / "run/summary.json").read_text()) == result
