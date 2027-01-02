"""Unit tests for machine-derived memory budgets."""
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest
import torch

import caliper._machine_budget as budget


def test_cuda_capabilities_use_selected_ordinal_and_keep_decisions_separate(monkeypatch):
    calls = []

    def query(kind, ordinal):
        calls.append(ordinal)
        return {"shared_segments": ordinal == 0}

    monkeypatch.setattr(budget.sys, "platform", "linux")
    monkeypatch.setitem(sys.modules, "caliper._netio", SimpleNamespace(
        _device_capabilities=query, _device_memory=lambda kind, ordinal: (0, 0, ordinal == 1)))
    monkeypatch.setattr(torch.cuda, "current_device", lambda: 1)
    assert budget._stream_memory("cuda") == (False, True)
    assert budget._stream_memory(torch.device("cuda:0")) == (True, False)
    assert budget._stream_memory("cuda:2") == (False, False)
    assert budget._stream_memory("cuda:-1") == (False, False)
    assert budget._stream_memory("cpu") == (False, False)
    assert calls == [1, 0, 2]

    monkeypatch.delenv("CALIPER_INTERP_MEMORY_BUDGET", raising=False)
    monkeypatch.setenv("CALIPER_GPU_MEMORY_BYTES", "24GiB")
    assert budget.detect_machine_info(device="cuda:1").cuda_shared_physical_memory
    assert budget.detect_machine_info(device="cuda:1").cuda_total_bytes == 24 << 30
    assert budget.interp_memory_budget_bytes("cuda:1", ram_bytes=8 << 30) == int(0.8 * (8 << 30))
    assert budget.interp_memory_budget_bytes("cuda:0", ram_bytes=8 << 30) == 24 << 30

    monkeypatch.setitem(sys.modules, "caliper._netio", None)
    assert budget._stream_memory("cuda:1") == (False, False)


def test_first_bare_cuda_budget_uses_current_device(monkeypatch, tmp_path):
    monkeypatch.setattr(sys, "platform", "linux")
    monkeypatch.setenv("CALIPER_MACHINE_RAM_BYTES", "8GiB")
    monkeypatch.delenv("CALIPER_INTERP_MEMORY_BUDGET", raising=False)
    monkeypatch.delenv("CALIPER_GPU_MEMORY_BYTES", raising=False)
    monkeypatch.setitem(sys.modules, "caliper._netio", SimpleNamespace(
        _device_capabilities=lambda kind, ordinal: {},
        _device_memory=lambda kind, ordinal: (0, 0, ordinal == 1),
    ))
    # Make Torch importable without loading a second copy of the real extension.
    (tmp_path / "torch.py").write_text(
        "from types import SimpleNamespace\n"
        "cuda = SimpleNamespace(current_device=lambda: 1, is_available=lambda: True,\n"
        "    get_device_properties=lambda device: SimpleNamespace(total_memory=24 << 30))\n"
    )
    monkeypatch.syspath_prepend(str(tmp_path))
    monkeypatch.delitem(sys.modules, "torch")
    assert not budget.detect_machine_info().cuda_shared_physical_memory
    assert "torch" not in sys.modules
    for _ in range(2):
        assert budget.interp_memory_budget_bytes("cuda") == int(0.8 * (8 << 30))
    assert budget.detect_machine_info(device="cuda").cuda_total_bytes == 24 << 30


def test_linux_available_memory_uses_memavailable_and_ancestor_room(monkeypatch):
    data = {
        "/proc/meminfo": "MemFree: 1 kB\nMemAvailable: 20 kB\nSwapFree: 999 kB\n",
        "/proc/self/cgroup": "0::/test/child\n",
        "/sys/fs/cgroup/test/child/memory.max": "max\n",
        "/sys/fs/cgroup/test/memory.max": "12000\n",
        "/sys/fs/cgroup/test/memory.current": "10000\n",
        "/sys/fs/cgroup/memory.max": "13000\n",
        "/sys/fs/cgroup/memory.current": "12500\n",
    }

    def read(path, **_kwargs):
        try:
            return data[str(path)]
        except KeyError:
            raise FileNotFoundError(path) from None

    monkeypatch.setattr(Path, "read_text", read)
    assert budget._linux_cgroup_memory_max() == 12000
    assert budget._linux_available_memory_bytes() == 500
    data["/sys/fs/cgroup/memory.current"] = "bad"
    assert budget._linux_available_memory_bytes() == 2000
    data["/sys/fs/cgroup/test/memory.current"] = "12001"
    assert budget._linux_available_memory_bytes() == 0
    data["/sys/fs/cgroup/test/memory.current"] = "bad"
    assert budget._linux_available_memory_bytes() == 20 * 1024
    data["/proc/meminfo"] = "MemAvailable: 0 kB"
    assert budget._linux_available_memory_bytes() == 0
    for text in ("MemFree: 30 kB", "MemAvailable: -1 kB", "MemAvailable: 1 MB", "MemAvailable:"):
        data["/proc/meminfo"] = text
        assert budget._linux_available_memory_bytes() is None
    del data["/proc/meminfo"]
    assert budget._linux_available_memory_bytes() is None
    data["/sys/fs/cgroup/test/memory.current"] = "11999"
    assert budget._linux_available_memory_bytes() == 1
    data["/proc/meminfo"] = "MemAvailable: 20 kB"
    data["/sys/fs/cgroup/test/child/memory.max"] = "0"
    assert budget._linux_cgroup_memory_max() == 0
    assert budget._linux_available_memory_bytes() == 0
    data["/sys/fs/cgroup/test/child/memory.current"] = "0"
    assert budget._linux_available_memory_bytes() == 0


def test_only_the_unified_cgroup_limits_memory(monkeypatch):
    from caliper._platform import system_linux as linux

    def read(path, **_kwargs):
        if path == Path(linux.MEMBERSHIP):
            return "0:cpu:/wrong\n0::/job\n"
        if path == Path(linux.GROUP_ROOT) / "job" / linux.GROUP_LIMIT:
            return "256"
        return "max"

    monkeypatch.setattr(Path, "read_text", read)
    assert linux._linux_cgroup_memory_max() == 256
    assert linux._parse_linux_mem_available("MemAvailable:1 kB") is None
    assert linux._parse_linux_mem_available(f"MemAvailable: {1 << 54} kB") is None


def test_zero_leaf_cgroup_cap_leaves_no_shared_room(monkeypatch):
    data = {
        "/proc/meminfo": "MemAvailable: 20 kB\n",
        "/proc/self/cgroup": "0::/test/child\n",
        "/sys/fs/cgroup/test/child/memory.max": "0\n",
        "/sys/fs/cgroup/test/child/memory.current": "0\n",
        "/sys/fs/cgroup/test/memory.max": "max\n",
    }

    def read(path, **_kwargs):
        try:
            return data[str(path)]
        except KeyError:
            raise FileNotFoundError(path) from None

    monkeypatch.setattr(Path, "read_text", read)
    assert budget._linux_available_memory_bytes() == 0


def test_parse_byte_size_valid_and_invalid():
    assert budget.parse_byte_size("1") == 1
    assert budget.parse_byte_size("1024") == 1024
    assert budget.parse_byte_size("1024 B") == 1024
    assert budget.parse_byte_size("10kb") == 10_000
    assert budget.parse_byte_size("2.5 MB") == 2_500_000
    assert budget.parse_byte_size("1.5 gb") == 1_500_000_000
    assert budget.parse_byte_size("2 TB") == 2_000_000_000_000
    assert budget.parse_byte_size("4 KiB") == 4 << 10
    assert budget.parse_byte_size("512mib") == 512 << 20
    assert budget.parse_byte_size("1.5 GiB") == (3 << 29)
    assert budget.parse_byte_size("2 TiB") == 2 << 40
    assert budget.parse_byte_size("  64 MiB  ") == 64 << 20

    for bad in (
        "",
        "   ",
        "0",
        "0 B",
        "0 MiB",
        "-1",
        "-10 GiB",
        "nan",
        "inf",
        "-inf",
        "10 XB",
        "10 K",
        "abc",
        "1.2.3 GB",
        True,
        False,
        float("nan"),
        float("inf"),
        0,
        -5,
    ):
        with pytest.raises(ValueError):
            budget.parse_byte_size(bad)  # type: ignore[arg-type]


@pytest.mark.parametrize(
    ("rule", "fn"),
    [
        (budget.HISTORY_BUDGET_RULE, budget.history_budget_bytes),
        (budget.WS_QUEUE_BUDGET_RULE, budget.ws_queue_budget_bytes),
        (budget.HUB_QUEUE_BUDGET_RULE, budget.hub_queue_budget_bytes),
        (budget.HUB_RETAINED_BUDGET_RULE, budget.hub_retained_budget_bytes),
        (budget.CONTROL_QUEUE_BUDGET_RULE, budget.control_queue_bytes),
        (budget.KEEP_BUDGET_RULE, budget.keep_bytes),
        (budget.PROGRAM_OUTPUT_BUDGET_RULE, budget.program_output_bytes),
    ],
)
def test_ram_share_rules_scale_without_upper_ceiling(monkeypatch, rule, fn):
    monkeypatch.delenv(rule.env_var, raising=False)
    for ram_gib in (0, 8, 64, 512):
        ram = ram_gib << 30
        expected = max(rule.floor_bytes, int(ram * rule.share))
        assert budget.derive_ram_share(rule, ram) == expected
        assert budget.resolve_ram_budget(rule, ram_bytes=ram) == expected
        assert fn(ram_bytes=ram) == expected

    # Floor applies at 0 and 8 GiB; 64 GiB and 512 GiB scale linearly with no cap.
    assert budget.derive_ram_share(rule, 0) == rule.floor_bytes
    assert budget.derive_ram_share(rule, 8 << 30) == rule.floor_bytes
    assert budget.derive_ram_share(rule, 512 << 30) == int((512 << 30) * rule.share)
    assert budget.derive_ram_share(rule, 512 << 30) > budget.derive_ram_share(rule, 64 << 30)


def test_resolve_ram_budget_env_override_and_invalid_fallback(monkeypatch, capsys):
    rule = budget.CONTROL_QUEUE_BUDGET_RULE
    monkeypatch.setenv(rule.env_var, "128 MiB")
    assert budget.resolve_ram_budget(rule, ram_bytes=64 << 30) == 128 << 20

    monkeypatch.setenv(rule.env_var, "not-a-size")
    resolved = budget.resolve_ram_budget(rule, ram_bytes=64 << 30)
    assert resolved == int((64 << 30) * rule.share)
    err_lines = capsys.readouterr().err.strip().splitlines()
    assert len(err_lines) == 1
    assert "[budget] ignoring" in err_lines[0]
    assert rule.env_var in err_lines[0]


def test_parse_cgroup_memory_max_and_linux_ram_cap(monkeypatch):
    monkeypatch.delenv("CALIPER_MACHINE_RAM_BYTES", raising=False)
    assert budget.parse_cgroup_memory_max("max\n") is None
    assert budget.parse_cgroup_memory_max("MAX") is None
    assert budget.parse_cgroup_memory_max("4294967296\n") == 4294967296
    assert budget.parse_cgroup_memory_max("0\n") == 0
    assert budget.parse_cgroup_memory_max("-1\n") is None
    assert budget.parse_cgroup_memory_max("garbage") is None
    assert budget.parse_cgroup_memory_max(str((1 << 64) - 1)) == (1 << 64) - 1
    assert budget.parse_cgroup_memory_max(str(1 << 64)) is None

    monkeypatch.setattr(
        budget.os,
        "sysconf",
        lambda name: 16_777_216 if name == "SC_PHYS_PAGES" else 4096,
        raising=False,
    )
    host_64g = 16_777_216 * 4096
    assert budget.physical_ram_bytes(platform="linux", cgroup_max_text="max\n") == host_64g
    assert budget.physical_ram_bytes(platform="linux", cgroup_max_text="0\n") == 0
    assert budget.physical_ram_bytes(platform="linux", cgroup_max_text=f"{4 << 30}\n") == 4 << 30
    assert budget.physical_ram_bytes(platform="linux", cgroup_max_text=f"{128 << 30}\n") == host_64g

    monkeypatch.setattr(sys, "platform", "linux")
    monkeypatch.delenv("CALIPER_INTERP_MEMORY_BUDGET", raising=False)
    monkeypatch.setattr(budget.os, "sysconf", lambda name: -1)
    monkeypatch.setattr(budget, "_psutil_physical_ram_bytes", lambda: 0)
    from caliper._platform import system_linux
    monkeypatch.setattr(system_linux, "_linux_cgroup_dirs", lambda: ())
    assert budget.interp_host_budget_bytes() == 1 << 30
    assert budget.interp_host_budget_bytes(0) == 0


def test_machine_ram_and_gpu_env_overrides(monkeypatch, capsys):
    monkeypatch.setenv("CALIPER_MACHINE_RAM_BYTES", "256 GiB")
    assert budget.physical_ram_bytes() == 256 << 30

    monkeypatch.setenv("CALIPER_MACHINE_RAM_BYTES", "bad")
    live_ram = budget.physical_ram_bytes()
    assert live_ram > 0
    assert "[budget] ignoring" in capsys.readouterr().err

    monkeypatch.setenv("CALIPER_GPU_MEMORY_BYTES", "48 GiB")
    assert budget.gpu_memory_bytes("mps") == 48 << 30
    assert budget.gpu_memory_bytes("cuda") == 48 << 30


def test_net_and_managed_use_machine_derived_budgets():
    import caliper._managed as managed
    import caliper._net as net

    assert net.MAX_CONTROL_BYTES >= budget.CONTROL_QUEUE_BUDGET_RULE.floor_bytes
    assert net.MAX_CONTROL_BYTES == budget.control_queue_bytes()
    assert managed.KEEP_BYTES >= budget.KEEP_BUDGET_RULE.floor_bytes
    assert managed.KEEP_BYTES == budget.keep_bytes()


def test_budget_import_stays_torch_free():
    code = (
        "import sys, caliper, caliper._machine_budget as b; "
        "assert b.physical_ram_bytes() > 0; "
        "assert b.gpu_memory_bytes() >= 0; "
        "assert 'caliper._netio' not in sys.modules; "
        "assert len(b._stream_memory('cuda:0')) == 2; "
        "print('torch' in sys.modules, 'caliper._native' in sys.modules)"
    )
    out = subprocess.run(
        [sys.executable, "-c", code],
        capture_output=True,
        text=True,
        check=True,
    )
    assert out.stdout.strip() == "False False"
