"""Register the remaining literal sites after migrate_limits.py.

Run each group once in order. A site template encloses its old expression in
brackets. The migration fails if a template no longer matches the source.
"""

from __future__ import annotations
import json
from pathlib import Path
import re
import sys
import tomllib

from migrate_limits import REGISTRY, add_import
from registry_limits import reference

END = "no reason, goes with Teardown and Stated Ends"
FRAME = "no reason, goes with Whole Publication"
JOB = "no reason, goes with Slow Commands as Jobs"
registry = REGISTRY.read_text()
sources = {}


def discard(*names):
    global registry
    for name in names:
        pattern = rf"\[limit\.{name}\]\n(?:[^\n]+\n)+\n?"
        registry, count = re.subn(pattern, "", registry)
        if count != 1:
            raise ValueError(name)


def discard_patterns(*patterns):
    global registry
    for pattern in patterns:
        registry, count = re.subn(
            r"^ +\{ file = .*pattern = '.*" + re.escape(pattern) + r".*\n",
            "",
            registry,
            flags=re.M,
        )
        if not count:
            raise ValueError(pattern)


def register(key, value, summary, source, bindings, kind="wait"):
    global registry
    heading = f"[limit.{key}]\n"
    if heading not in registry:
        registry = (
            registry.rstrip()
            + "\n\n"
            + heading
            + (
                f"summary = {json.dumps(summary)}\nsource = {json.dumps(source)}\n"
                f'status = "active"\nclass = "{kind}"\nvalue = {json.dumps(value)}\n'
            )
        )
    start = registry.index(heading) + len(heading)
    end = registry.find("\n\n", start)
    end = end if end >= 0 else len(registry.rstrip())
    entry = registry[start:end]
    if tomllib.loads(entry)["value"] != value:
        raise ValueError(key)
    if "bindings = [" not in entry:
        entry += "\nbindings = [\n]"
    pos = entry.index("\n]", entry.index("bindings = ["))
    for b in bindings:
        if isinstance(b, str):
            line = json.dumps(b)
        else:
            file, name = b
            line = f'{{ file = "{file}", name = "{name}" }}'
        if line + "," not in entry:
            entry = entry[:pos] + "\n    " + line + "," + entry[pos:]
    registry = registry[:start] + entry + registry[end:]


def change(file, old, new):
    text = sources.get(file, Path(file).read_text())
    if old not in text:
        raise ValueError((file, old))
    sources[file] = text.replace(old, new)


def bind(file, key, value, summary, *templates, reason=END, kind="wait"):
    register(key, value, summary, reason, [file], kind)
    ref = reference(file, key)
    for template in templates:
        left, old, right = re.split(r"[\[\]]", template)
        change(file, left + old + right, left + ref + right)
    text = sources[file]
    if not any(
        marker in text
        for marker in (
            '"protocol/limits.gen.h"',
            "<caliper/limits.gen.hpp>",
            "_limits_gen as _limits",
            "import * as limits from",
        )
    ):
        sources[file] = add_import(Path(file), text)


def sdk():
    discard("cpp_poll_cadence", "py_controls_poll_cadence", "py_interp_hosted_poll_s")
    discard_patterns(
        "CEILING_S = ",
        "WAIT_EMPTY = ",
        "_SHRINK_MIN_INTERVAL_S =",
        "kLinuxPsiDuration =",
        "kLinuxPsiAverageWindow =",
        "_PSI_FULL_DURATION =",
        "_PSI_AVERAGE_WINDOW =",
        "_PSI_POLL_INTERVAL =",
        "kProtocolHeartbeatMs = 10000",
        "PROTOCOL_HEARTBEAT_S: float = 10",
    )
    c = "sdk/cpp/src/"
    p = "sdk/python/caliper/"
    for file, name, value, key, summary in (
        (
            "controls_state",
            "ControlsOrderPoll",
            5,
            "control_order",
            "Check for earlier control messages.",
        ),
        (
            "controls_state",
            "ControlsPausePoll",
            25,
            "control_pause",
            "Check for a change to the pause state.",
        ),
        (
            "controls_state",
            "ControlsStepReport",
            100,
            "control_step_report",
            "Publish a step count to control clients.",
        ),
        (
            "run_impl",
            "WaitConnectedPoll",
            10,
            "connection",
            "Check whether the sender has a connection.",
        ),
        (
            "run_impl",
            "SceneDrainPoll",
            4,
            "scene_drain",
            "Check for a free scene slot.",
        ),
        (
            "program_runtime",
            "ReaperPoll",
            10,
            "program_reaper",
            "Check for a program that can release its resources.",
        ),
    ):
        bind(c + file + ".cpp", key + "_ms", value, summary, f"k{name}Ms = [{value}]")
    bind(
        c + "local_shm.cpp",
        "shm_completion_ms",
        2,
        "Check for completion of a local copy.",
        "kCompletionPoll{[2]}",
    )
    bind(c + "run_impl.cpp", "connection_ms", 10, "", "milliseconds([10])")
    bind(
        "sdk/python/src/_native.mm",
        "py_native_poll_us",
        500,
        "Return control to the Python event loop.",
        "microseconds([500])",
    )
    f = p + "_controls.py"
    for name, key, value in (
        ("ACTION_WAIT_S", "wire_action_wait_ms", 600000),
        ("DETAILS_TIMEOUT_S", "wire_details_timeout_ms", 2000),
    ):
        bind(f, key, value, "", f"{name} = [{value / 1000}]")
        change(f, reference(f, key), reference(f, key) + " / 1000")
    for name, val, summary in (
        ("WAIT_POLL_S", 0.1, "Check the pending control queue."),
        ("STEPS_REPORT_S", 0.1, "Publish the step count."),
        ("RUN_REPORT_S", 1.0, "Publish the current run state."),
        ("LINGER_CHECK_S", 0.25, "Check for controls after the run ends."),
    ):
        bind(
            f,
            "py_control_" + name.lower(),
            val,
            summary,
            f"{name} = [{val}]",
            reason=FRAME,
        )
    bind(
        p + "_net_controls.py",
        "py_control_recheck_s",
        0.002,
        "Check for a change to a held run state.",
        "RECHECK_S = [0.002]",
    )
    bind(
        p + "_adapter.py",
        "py_adapter_sleep_s",
        2e-5,
        "Yield the adapter thread after a busy wait.",
        "5e-4 else [2e-5]",
    )
    bind(
        p + "_adapter.py",
        "py_adapter_spin_s",
        5e-4,
        "Switch the adapter from a yield to a timed wait.",
        "now - start < [5e-4]",
    )
    f = p + "_inproc.py"
    bind(
        f,
        "py_event_slice_s",
        0.1,
        "Check for a training thread exit.",
        "run_event_loop([0.1],",
    )
    bind(
        f,
        "py_event_return_s",
        0.25,
        "Return from the frame loop if the worker finished before entry.",
        "run_event_loop(_limits.PY_EVENT_SLICE_S, [0.25])",
    )
    bind(
        f,
        "py_training_join_s",
        0.1,
        "Check for a training thread exit after the window closes.",
        "worker.join([0.1])",
    )
    f = p + "_net.py"
    bind(
        f,
        "py_final_send_s",
        1.0,
        "Wait for an error or shutdown frame to leave the socket.",
        "exc.error, True))), [1.0])",
        "ws.send(bye), [1.0])",
    )
    bind(
        f,
        "py_peer_close_s",
        3.0,
        "Wait for the server or a rejected connection to close.",
        "), [3.0])",
    )
    bind(f, "py_net_shutdown_wait_s", 2.0, "", '"shutdown"), [2.0])')
    bind(
        f,
        "py_net_stop_poll_s",
        0.005,
        "Inspect the outgoing queue during shutdown.",
        "asyncio.sleep([0.005])",
    )
    for file in (f, p + "_net_native.py"):
        bind(
            file,
            "py_network_join_s",
            5,
            "Wait for the network thread to exit.",
            "_thread.join([5])",
        )
    f = p + "_net_native.py"
    bind(
        f,
        "py_native_drain_poll_s",
        0.002,
        "Inspect the native queue at shutdown.",
        "time.sleep([0.002])",
    )
    bind(
        f,
        "py_native_ready_poll_s",
        0.01,
        "Check the native connection state.",
        "time.sleep([0.01])",
    )
    f = p + "_net_ring.py"
    bind(f, "py_flush_timeout_s", 5.0, "", "timeout: float = [5.0]")
    bind(
        f,
        "py_net_copy_poll_s",
        0.001,
        "Inspect the network ring for a complete copy.",
        "time.sleep([0.001])",
    )
    bind(
        f,
        "py_tick_min_s",
        1e-4,
        "Schedule the next network tick after a late copy.",
        "time.perf_counter() + [1e-4]",
        reason=FRAME,
    )
    f = p + "_programs.py"
    bind(
        f,
        "py_cadence_ceiling_s",
        10.0,
        "Cap the step interval of a paced program.",
        "CEILING_S = [10.0]",
        reason=FRAME,
    )
    bind(
        f,
        "py_cadence_empty_wait_s",
        2e-4,
        "Classify a short synchronization as an empty queue.",
        "WAIT_EMPTY = [2e-4]",
        reason=FRAME,
    )
    bind(
        p + "_ring.py",
        "py_ring_copy_poll_s",
        50e-6,
        "Check for a complete device copy.",
        "time.sleep([50e-6])",
    )
    bind(
        p + "_ring.py",
        "py_ring_check_s",
        0.002,
        "Check for work in a local ring.",
        "interval: float = [0.002]",
    )
    for file in ("agent/scripted.py", "agent/stub_transport.py"):
        bind(
            p + file,
            "py_stub_stall_s",
            3600,
            "Hold a scripted reply until cancellation.",
            "asyncio.sleep([3600])",
        )
    bind(
        p + "examples/mnist.py",
        "py_demo_control_poll_s",
        0.05,
        "Check for a demo control action.",
        "time.sleep([0.05])",
    )
    change(
        p + "examples/mnist.py",
        "from .. import _limits_gen",
        "from caliper import _limits_gen",
    )
    bind(
        p + "interp/_hosted.py",
        "py_hosted_blocked_s",
        0.05,
        "Check pending controls while the interpreter blocks.",
        "timeout=[0.05] if blocked",
    )
    bind(
        p + "interp/_hosted.py",
        "py_hosted_idle_s",
        1.0,
        "Check for interpreter work when idle.",
        "if blocked else [1.0])",
    )
    bind(
        p + "live.py",
        "py_live_poll_s",
        0.05,
        "Check for the live viewer.",
        "time.sleep([0.05])",
    )
    bind(
        p + "live.py",
        "py_live_close_s",
        0.01,
        "Check for the end of a live run.",
        "time.sleep([0.01])",
    )
    f = p + "_memory_pressure.py"
    bind(
        f,
        "py_shrink_min_interval_s",
        1.0,
        "Space out requests to release cached data.",
        "_SHRINK_MIN_INTERVAL_S = [1.0]",
        reason=FRAME,
    )
    g = "src/protocol/base/memory_pressure.h"
    for file, pressure, average, poll in (
        (g, "kLinuxPsiDuration", "kLinuxPsiAverageWindow", "milliseconds([500])"),
        (f, "_PSI_FULL_DURATION", "_PSI_AVERAGE_WINDOW", "_PSI_POLL_INTERVAL = [0.5]"),
    ):
        bind(
            file,
            "psi_pressure_s",
            30.0,
            "Sustained full stall before a critical pressure event.",
            pressure + " = [30.0]",
            reason="systemd-oomd 255, oomd.conf, DefaultMemoryPressureDurationSec.",
        )
        bind(
            file,
            "psi_average_s",
            10.0,
            "Window for the Linux full stall average.",
            average + " = [10.0]",
            reason="Linux kernel Documentation/accounting/psi.rst, avg10.",
        )
        bind(
            file,
            "pressure_poll_ms" if file == g else "py_pressure_poll_s",
            500 if file == g else 0.5,
            "Check for pressure while the monitor has no signal.",
            poll,
        )
    bind(
        g,
        "psi_trigger_us",
        2000000,
        "Window for a full stall trigger in microseconds.",
        "microseconds([2'000'000])",
        reason="Linux kernel Documentation/accounting/psi.rst, maximum supported trigger window of two seconds on unprivileged descriptors.",
    )
    f = p + "_watchdog.py"
    bind(
        f,
        "progress_heartbeat_ms",
        10000,
        "Time between progress reports.",
        "PROTOCOL_HEARTBEAT_S: float = [10.0]",
        reason=JOB,
    )
    change(f, "_limits.PROGRESS_HEARTBEAT_MS", "_limits.PROGRESS_HEARTBEAT_MS / 1000")
    bind(
        "src/core/jobs/progress_watchdog.h",
        "progress_heartbeat_ms",
        10000,
        "",
        "kProtocolHeartbeatMs = [10000]",
    )


def main():
    for group in sys.argv[1:]:
        {"sdk": sdk}[group]()
    tomllib.loads(registry)
    for file, text in sources.items():
        Path(file).write_text(text)
    REGISTRY.write_text(registry)


if __name__ == "__main__":
    main()
