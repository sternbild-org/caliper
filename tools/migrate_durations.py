"""Register the remaining literal sites after migrate_limits.py.

Run with "sdk host views sizes pending futures budgets remaining", then write the limits registry.
A site template encloses its old expression in
brackets. The migration fails if a template no longer matches the source.
"""

from __future__ import annotations
import json
from pathlib import Path
import re
import sys
import tomllib

from migrate_limits import REGISTRY, add_import
from registry_limits import markers, reference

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


def host():
    f = "src/agent/acp/acp_client.cpp"
    bind(
        f,
        "acp_exit_ms",
        1000,
        "Wait for an agent process to exit.",
        "process->wait_for([1000],",
    )
    bind(
        f,
        "acp_min_stall_ms",
        1000,
        "Reject a stall window below this bound.",
        "stall_timeout_ms < [1000]",
        reason=JOB,
    )
    bind(
        f,
        "acp_wait_slice_ms",
        100,
        "Check cancellation during an agent turn.",
        "milliseconds([100])",
    )
    bind(
        f,
        "acp_min_slice_ms",
        1,
        "Wait for at least one clock unit on a positive remainder.",
        "milliseconds([1])",
        reason="The wait API takes whole milliseconds. Zero requests an immediate probe.",
    )
    bind(
        "src/agent/mcp/api_file.cpp",
        "endpoint_reread_ms",
        100,
        "Read the endpoint file again after a parse error.",
        "milliseconds([100])",
        reason=FRAME,
    )
    bind(
        "src/app/alive/alive_host.cpp",
        "store_poll_ns",
        1000000000,
        "Check for new store samples.",
        "kStorePollIntervalNs = [1'000'000'000LL]",
        reason=FRAME,
    )
    f = "src/app/alive/heartbeat.h"
    bind(
        f,
        "step_pulse_hold_ns",
        250000000,
        "Keep the step indicator visible after a step.",
        "kStepPulseHoldNs = [250'000'000LL]",
        reason=FRAME,
    )
    bind(
        f,
        "step_pulse_break_ns",
        50000000,
        "Separate consecutive step pulses.",
        "kStepPulseBreakNs = [50'000'000LL]",
        reason=FRAME,
    )
    bind(
        "src/app/alive/load_log.cpp",
        "load_elapsed_display_s",
        1e12,
        "Upper bound of the elapsed time display.",
        "kMaxFormatSeconds = [1.0e12]",
        reason=FRAME,
    )
    f = "src/app/builder/agent_settings.cpp"
    bind(
        f,
        "feature_child_poll_ms",
        50,
        "Check a feature installation for cancellation.",
        "p->wait_for([50],",
        reason=JOB,
    )
    bind(
        f,
        "feature_install_ms",
        1800000,
        "End an installation without a completion event.",
        "kFeatureInstallTimeoutMs = [30 * 60 * 1000]",
        reason=JOB,
    )
    bind(
        f,
        "feature_reap_s",
        5,
        "Wait for the child after a stop request.",
        "seconds([5])",
    )
    bind(
        "src/app/builder/agent_settings.h",
        "local_offer_probe_ms",
        500,
        "Wait for the local endpoint to report available models.",
        "timeout_ms = [500]",
        reason=JOB,
    )
    bind(
        "src/app/builder/blueprint_ui_driver.h",
        "gesture_wait_s",
        86400.0,
        "Reject a longer gesture wait.",
        "seconds > [86400.0]",
        reason=JOB,
    )
    bind(
        "src/app/builder/inline_chat_acp.cpp",
        "chat_turn_poll_ms",
        20,
        "Check the active chat turn.",
        "milliseconds([20])",
        reason=JOB,
    )
    bind(
        "src/app/pages/landing_screen.cpp",
        "recent_label_s",
        5.0,
        "Show the most recent time as just now.",
        "seconds < [5.0]",
        reason=FRAME,
    )
    for f in (
        "src/app/platform/login_shell_env.cpp",
        "src/cli/cli_setup.cpp",
        "src/cli/cli_demo.cpp",
    ):
        bind(
            f,
            "process_min_wait_ms",
            1,
            "Round up a positive wait to the next millisecond.",
            "wait_ms = [1];",
            reason="The platform poll interface has whole millisecond units. Zero requests an immediate probe.",
        )
        bind(
            f,
            "process_pipe_poll_ms",
            2,
            "Inspect the child pipes for data and termination.",
            "milliseconds([2])",
        )
    bind(
        "src/cli/cli_setup.cpp",
        "demo_git_probe_timeout_ms",
        10000,
        "",
        "kProbeTimeoutMs = [10000]",
    )
    bind(
        "src/cli/cli_demo.cpp",
        "demo_process_poll_ms",
        10,
        "Check for the end of the demo.",
        "milliseconds([10])",
    )
    f = "src/core/jobs/progress_watchdog.h"
    bind(
        f,
        "silence_heartbeats",
        3,
        "Count consecutive missed heartbeat intervals.",
        "kDefaultSilenceMs = [3] *",
        reason=JOB,
    )
    bind(
        "src/core/jobs/job_system.cpp",
        "job_shutdown_poll_ms",
        1,
        "Check for a job to finish after shutdown.",
        "milliseconds([1])",
    )
    bind(
        "src/core/platform/child_process_posix.cpp",
        "child_exit_poll_ms",
        5,
        "Check whether a child process exited.",
        "milliseconds([5])",
    )
    for f in (
        "src/core/platform/feed_provider_mac.mm",
        "src/core/platform/feed_provider_win.cpp",
    ):
        bind(
            f,
            "feed_stop_poll_ms",
            20,
            "Check for a stop request between samples.",
            "milliseconds([20])",
        )
    bind(
        "src/core/platform/feed_provider_win.cpp",
        "feed_windows_poll_ms",
        50,
        "Check the Windows feed during startup.",
        "Sleep([50])",
    )
    f = "src/core/platform/subprocess.cpp"
    bind(
        f,
        "process_poll_first_ms",
        1,
        "First wait before a child exit check.",
        "nap_ms = [1];",
    )
    bind(
        f,
        "process_poll_max_ms",
        20,
        "Last interval between child exit checks.",
        "nap_ms < [20]",
        "nap_ms * 2 : [20]",
    )
    bind(
        f,
        "process_io_poll_ms",
        100,
        "Check the child status between pipe reads.",
        "wait_ms < [100]",
        "wait_ms : [100]);",
    )
    f = "src/core/runner/model_runner.cpp"
    bind(
        f,
        "runner_reap_ms",
        2000,
        "Wait for the model process to exit after a kill.",
        "proc->wait([2000],",
    )
    bind(
        f,
        "runner_close_poll_ms",
        10,
        "Check for the final message from the run.",
        "r.conn->poll([10])",
    )
    bind(
        f,
        "runner_wake_ms",
        20,
        "Check the runner for work or a closed connection.",
        "milliseconds([20])",
    )
    discard_patterns("kDefaultSilenceMs = 3")
    f = "src/compute/programs/piece_checks.cpp"
    bind(f, "program_time_ms_min", 0.01, "", "*d.time_ms >= [0.01]")
    bind(f, "program_time_ms_max", 50, "", "*d.time_ms <= [50.0]")
    bind(
        f,
        "piece_draw_frame_ms_min",
        0.1,
        "Minimum draw pass duration in milliseconds.",
        "*d.frame_ms >= [0.1]",
        reason="Piece manifest draw.frame_ms range in the piece schema, minimum 0.1 ms.",
        kind="input_safety",
    )
    discard("py_net_reconnect_backoff", "web_viewer_reconnect_backoff")
    for file, initial, maximum in (
        (
            "src/protocol/net/net_sender.cpp",
            "backoff_ms = [500]",
            "backoff_ms * 2, [30000]",
        ),
        (
            "web/src/client/socket.ts",
            "RECONNECT_BASE_MS = [500]",
            "RECONNECT_CAP_MS = [30_000]",
        ),
    ):
        bind(
            file,
            "reconnect_initial_ms",
            500,
            "Delay before a disconnected stream tries to reconnect.",
            initial,
        )
        bind(
            file,
            "reconnect_cap_ms",
            30000,
            "Longest delay between reconnect attempts.",
            maximum,
        )
    f = "src/protocol/net/hub.cpp"
    bind(
        f,
        "hub_expire_ms",
        100,
        "Inspect ended sessions for expiry.",
        "last_expire_ms >= [100]",
    )
    bind(
        f,
        "hub_publish_ms",
        20,
        "Publish a new session list.",
        "last_publish_ms < [20]",
        reason=FRAME,
    )
    bind(
        "src/protocol/net/net_sender.h",
        "subscription_interval_ns",
        16666667,
        "Initial frame interval in nanoseconds.",
        "interval_ns = [16666667]",
        reason="Caliper Net default rate of 60 Hz. One second divided by 60 rounds to 16666667 ns.",
    )


def local(file, key, name, value, summary, reason, anchor):
    register(key, value, summary, reason, [(file, name)])
    start, end = markers(file)
    text = sources.get(file, Path(file).read_text())
    if start not in text:
        offset = text.index(anchor)
        sources[file] = text[:offset] + start + "\n" + end + "\n\n" + text[offset:]


def views():
    r = "src/runtime/"
    bind(
        r + "blueprint_runtime/blueprint_controls.cpp",
        "control_hold_s",
        5,
        "Release a local control after a missing acknowledgement.",
        "kHoldFor{[5]}",
        reason=FRAME,
    )
    bind(
        r + "blueprint_runtime/blueprint_offscreen.cpp",
        "piece_ui_frame_ms_default",
        4,
        "",
        "comp->frame_ms : [4.0]",
    )
    f = r + "catalog_providers/live_catalog.h"
    for name, seconds, summary in (
        ("wanted", 2, "Treat a recently read view as current."),
        ("idle_copy", 1, "Copy an idle view to the catalog."),
        ("rate_window", 5, "Compute the rate of new samples."),
    ):
        bind(
            f,
            "catalog_" + name + "_ns",
            seconds * 10**9,
            summary,
            name + "_ns = [" + str(seconds * 10**9) + "ull]",
            reason=FRAME,
        )
    for file in ("surface.mm", "surface_linux.cpp"):
        bind(
            r + "instrument_process/" + file,
            "surface_stop_delay_ms",
            500,
            "Reveal the Stop button during a frame wait.",
            "kShowStopDelay{[500]}",
            reason=FRAME,
        )
    bind(
        r + "interface_engine/ui_anim.h",
        "ui_animation_s",
        0.22,
        "Default time for a UI transition.",
        "kDefaultDuration = [0.22]",
        reason=FRAME,
    )
    bind(
        r + "interface_engine/ui_clock.h",
        "ui_await_grace_s",
        5,
        "Allow a pending UI task to finish.",
        "seconds([5])",
        reason=JOB,
    )
    a = r + "live/"
    bind(
        a + "live_attach.cpp",
        "live_relist_ns",
        1000000000,
        "Refresh the list of local sessions.",
        "kRelistNs = [1000ull * 1000 * 1000]",
        reason=FRAME,
    )
    bind(
        a + "live_attach.cpp",
        "live_stats_ns",
        1000000000,
        "Report latency and frame count per second.",
        "kStatsNs = [1000ull * 1000 * 1000]",
        reason="The viewer reports a count per second. The clock unit is one nanosecond.",
    )
    bind(
        a + "live_controls.cpp",
        "live_pick_wait_ns",
        2000000000,
        "Wait for the requested selection details.",
        "kPickWaitNs = [2000000000ull]",
        reason=FRAME,
    )
    bind(
        a + "live_net_source.mm",
        "live_close_poll_ms",
        20,
        "Check for a close event on the network link.",
        "client_->poll([20])",
    )
    bind(
        a + "live_net_source.mm",
        "live_stop_poll_ms",
        100,
        "Check for a stop request between connection attempts.",
        "until - monotonic_ms(), [100])",
    )
    bind(
        a + "live_views.cpp",
        "live_gpu_wait_s",
        5,
        "Wait for the graphics queue to finish.",
        "seconds([5])",
        reason=FRAME,
    )
    bind(
        a + "live_views.cpp",
        "live_gpu_poll_us",
        100,
        "Probe the graphics queue for completion.",
        "microseconds([100])",
        reason=FRAME,
    )
    bind(
        a + "live_views_draw.cpp",
        "wire_control_rate_hz",
        30,
        "",
        "kHoverMs = 1000.0 / [30.0]",
    )
    bind(
        a + "ui_scene_host.cpp",
        "hover_pick_ms",
        33.0,
        "Minimum interval between hover selections.",
        "kHoverPickIntervalMs = [33.0]",
        reason="Caliper Net control rate of 30 Hz to the nearest millisecond.",
    )
    bind(
        a + "viewer_main.mm",
        "wire_default_rate_hz",
        60,
        "",
        "timerWithTimeInterval:1.0 / [60.0]",
    )
    bind(
        a + "viewer_main.mm",
        "viewer_pump_us",
        16000,
        "Interval between viewer frames.",
        "usleep([16000])",
        reason="The 60 Hz display frame budget uses 16 whole milliseconds.",
    )
    bind(
        r + "ui/work_area.h",
        "work_area_open_s",
        0.5,
        "Show a panel after a hover.",
        "kOpenDelay = [0.5]",
        reason=FRAME,
    )
    bind(
        r + "ui/work_area.h",
        "work_area_close_s",
        2.0,
        "Hide a panel after a hover ends.",
        "kCloseDelay = [2.0]",
        reason=FRAME,
    )
    bind(
        "web/wasm/src/main.cpp",
        "web_facts_ms",
        100.0,
        "Publish new view facts on a later frame.",
        "sent_ms < [100.0]",
        reason=FRAME,
    )
    bind("web/wasm/src/web_input.cpp", "wire_default_rate_hz", 60, "", "1.0f / [60.0f]")
    f = "examples/embed_host/embed_host.h"
    local(
        f,
        "embed_exit_s",
        "CALIPER_EXAMPLE_EXIT_SECONDS",
        1.0,
        "Stop the offscreen example after startup.",
        END,
        "#include",
    )
    change(f, "seconds = 1.0;", "seconds = CALIPER_EXAMPLE_EXIT_SECONDS;")
    frame = "A frame at the default Caliper Net display rate of 60 Hz has 16 whole milliseconds."
    local(
        f,
        "example_frame_ms",
        "CALIPER_EXAMPLE_FRAME_MS",
        16,
        "Pace the example frame loop.",
        frame,
        "#include",
    )
    change(f, "milliseconds(16)", "milliseconds(CALIPER_EXAMPLE_FRAME_MS)")
    f = "examples/embed_host/main.mm"
    local(f, "wire_default_rate_hz", "EXAMPLE_FRAME_HZ", 60, "", frame, "#import")
    change(f, "1.0 / 60.0", "1.0 / EXAMPLE_FRAME_HZ")
    f = "examples/mnist/mnist.cpp"
    for ms, name, summary in (
        (20, "PAUSE", "Check for cancellation while paused."),
        (1, "STOP", "Check for job completion."),
    ):
        local(
            f,
            "mnist_" + name.lower() + "_ms",
            "MNIST_" + name + "_MS",
            ms,
            summary,
            END,
            "#include",
        )
        change(f, f"milliseconds({ms})", f"milliseconds(MNIST_{name}_MS)")
    f = "examples/mnist/train.cpp"
    for ms, name, summary in (
        (10, "TRAIN", "Check the worker and the training session."),
        (50, "VIEWER", "Check whether the viewer attached."),
        (100, "LINGER", "Update the final session state."),
        (15, "ATTACH", "Check the attachment result."),
        (16, "FRAME", "Pace the example frame loop."),
    ):
        local(
            f,
            "example_frame_ms" if ms == 16 else "mnist_" + name.lower() + "_ms",
            "MNIST_" + name + "_MS",
            ms,
            summary,
            frame if ms == 16 else END,
            "#include",
        )
        change(f, f"milliseconds({ms})", f"milliseconds(MNIST_{name}_MS)")
    local(
        f,
        "mnist_attach_s",
        "MNIST_ATTACH_SECONDS",
        15.0,
        "Wait for the training window to attach.",
        END,
        "#include",
    )
    for expr in (
        "timeout_s = 15.0",
        "(std::max)(15.0, args.wait) : 15.0",
        "args.wait : 15.0",
    ):
        change(f, expr, expr.replace("15.0", "MNIST_ATTACH_SECONDS"))
    local(
        f,
        "mnist_wait_s",
        "MNIST_WAIT_SECONDS",
        120.0,
        "Wait for a viewer to connect to the demo.",
        END,
        "#include",
    )
    change(f, "double wait = 120.0;", "double wait = MNIST_WAIT_SECONDS;")
    base = Path("examples/mnist/pieces")
    for path in sorted(base.glob("mnist_class_axes/*/ui.luau")):
        if "local TRANSITION_SECONDS =" not in path.read_text():
            continue
        f = str(path)
        local(
            f,
            "mnist_transition_s",
            "TRANSITION_SECONDS",
            0.5,
            "Interpolate between the digit projections.",
            "TeaserRenderer.js, framesPerTransition. Thirty frames at 60 Hz take half a second.",
            "local TRANSITION_SECONDS",
        )
        change(
            f,
            next(
                l
                for l in sources[f].splitlines(True)
                if l.startswith("local TRANSITION_SECONDS =")
            ),
            "",
        )
    for piece, anchor in (
        ("stroke_evidence", "local RETRY_START, RETRY_MAX = 1.0, 30.0"),
        ("digit_draw_pad", "local age, retry = 0.0, 1.0"),
        ("mnist_transform_probe", "local pending_age, retry_delay = 0.0, 1.0"),
    ):
        for path in sorted(base.glob(piece + "/*/ui.luau")):
            if anchor not in path.read_text():
                continue
            f = str(path)
            local(
                f,
                "evaluation_retry_s",
                "RETRY_START",
                1.0,
                "First wait for a missing evaluation result.",
                FRAME,
                anchor,
            )
            local(
                f,
                "evaluation_retry_cap_s",
                "RETRY_MAX",
                30.0,
                "Longest wait before another request for a missing result.",
                FRAME,
                anchor,
            )
            if piece == "stroke_evidence":
                change(f, anchor + "\n", "")
            elif piece == "digit_draw_pad":
                change(f, anchor, "local age, retry = 0.0, RETRY_START")
                change(f, "retry = 1.0", "retry = RETRY_START")
                change(f, "math.min(30.0, retry", "math.min(RETRY_MAX, retry")
            else:
                change(f, anchor, "local pending_age, retry_delay = 0.0, RETRY_START")
                change(
                    f,
                    "retry_delay = request, ids, 0, 1",
                    "retry_delay = request, ids, 0, RETRY_START",
                )
                change(
                    f,
                    "math.min(retry_delay * 2, 30)",
                    "math.min(retry_delay * 2, RETRY_MAX)",
                )
    base = r + "blueprint_runtime/stroke_evidence"
    bind(
        base + ".h",
        "evaluation_retry_s",
        1.0,
        "",
        "full_retry_ = [1]",
        "scores_retry_ = [1]",
    )
    bind(base + ".cpp", "evaluation_retry_s", 1.0, "", "retry = accepted ? [1]")
    bind(
        base + ".cpp", "evaluation_retry_cap_s", 30.0, "", "std::min([30.0], 2 * retry)"
    )


def sizes():
    discard_patterns("SERIES_CAPACITY = 4096", "kSeriesLocalCapacity = 4096")
    p = "sdk/python/caliper/"
    c = "sdk/cpp/include/caliper/caliper.hpp"
    for f in (p + "_convert.py", p + "_net_ring.py", c):
        bind(
            f,
            "wire_series_retain_min",
            4096,
            "",
            "kSeriesLocalCapacity = [4096]" if f == c else "SERIES_CAPACITY = [4096]",
        )
    h = "sdk/c/include/caliper/live_net.h"
    audio = "web/src/audio/player.ts"
    change(
        audio,
        "// Self-contained module with zero relative imports so it compiles cleanly under\n// web/tsconfig.json and bundles directly with web/build.mjs.\n",
        "",
    )
    for name, cpp, value, summary in (
        ("MIN_RATE_HZ", "MinSampleRateHz", 8000, "Minimum audio sample rate in hertz."),
        (
            "MAX_RATE_HZ",
            "MaxSampleRateHz",
            192000,
            "Maximum audio sample rate in hertz.",
        ),
        (
            "MAX_CHANNELS",
            "MaxChannels",
            2,
            "Maximum channel count of a mono or stereo clip.",
        ),
        (
            "MAX_FRAMES",
            "MaxFrames",
            16760832,
            "Maximum frame count of a mono float32 clip.",
        ),
    ):
        k = "wire_audio_" + name.lower()
        macro = "CALIPER_NET_AUDIO_" + name
        register(
            k,
            value,
            summary,
            "Caliper Net AUDIO layout in live_net.h. A mono frame takes four bytes of the resource payload."
            if name == "MAX_FRAMES"
            else "Caliper Net AUDIO format in sdk/c/include/caliper/live_net.h, sample rate and channel fields.",
            [(h, macro)],
            "input_safety",
        )
        change(
            h,
            next(
                l
                for l in sources.get(h, Path(h).read_text()).splitlines(True)
                if l.startswith("#define " + macro + " ")
            ),
            "",
        )
        bind(c, k, value, "", f"kAudio{cpp} = [{value}]")
        for f in (p + "_wire_frame.py", "web/src/protocol/messages.ts", audio):
            label = name.replace("RATE_HZ", "SAMPLE_RATE") if f == audio else name
            old = "16_760_832" if f == audio and name == "MAX_FRAMES" else str(value)
            bind(f, k, value, "", f"AUDIO_{label} = [{old}]")
    bind(c, "wire_resource_max_bytes", 67043328, "", "kAudioMaxBytes = [67043328]")
    bind(
        audio,
        "wire_resource_max_bytes",
        67043328,
        "",
        "AUDIO_MAX_PAYLOAD_BYTES = [67_043_328]",
    )
    for f, name, key, old, value, summary in (
        (
            audio,
            "DEFAULT_MAX_CLIPS",
            "web_audio_clips",
            "16",
            16,
            "Maximum number of audio clips in the browser cache.",
        ),
        (
            audio,
            "DEFAULT_MAX_BYTES",
            "web_audio_bytes",
            "64 * 1024 * 1024",
            64 << 20,
            "Byte capacity of the browser audio cache.",
        ),
        (
            audio,
            "MAX_ACTIONS_PER_FRAME",
            "web_audio_actions",
            "16",
            16,
            "Maximum number of audio actions per frame.",
        ),
        (
            "web/wasm/src/net_source.h",
            "kSeriesCapacity",
            "web_series_capacity",
            "65536",
            65536,
            "Retained browser samples per series.",
        ),
        (
            "src/core/runner/run_connection.h",
            "kMaxSnapshotsPerView",
            "runner_snapshot_count",
            "64",
            64,
            "Retained snapshots per run view.",
        ),
        (
            "src/core/runner/run_connection.h",
            "kMaxSnapshotHistoryBytes",
            "runner_snapshot_bytes",
            "64ull << 20",
            64 << 20,
            "Bytes retained for run snapshots.",
        ),
        (
            "web/src/views/picker.ts",
            "MAX_OPTIONS",
            "picker_index_options",
            "256",
            256,
            "Show a numeric input above this many indices.",
        ),
        (
            "src/runtime/live/live_controls.cpp",
            "kMaxIndexEntries",
            "picker_index_options",
            "256",
            256,
            "",
        ),
        (
            "src/app/builder/agent_settings.cpp",
            "kMaxOutput",
            "probe_max_output_bytes",
            "4u << 20",
            4 << 20,
            "",
        ),
        (
            "src/runtime/instrument_host/instrument_loader.cpp",
            "kMaxStampBytes",
            "stamp_bytes",
            "64 * 1024",
            65536,
            "Maximum size of the instrument stamp in bytes.",
        ),
        (
            "src/app/shell/demo_workspace.cpp",
            "kMaxManifestBytes",
            "demo_manifest_bytes",
            "64u * 1024u",
            65536,
            "Maximum manifest or receipt size in bytes.",
        ),
        (
            "src/app/shell/demo_workspace.cpp",
            "kMaxDemoSubdirs",
            "demo_subdirs",
            "512u",
            512,
            "Maximum demo directory count in a search.",
        ),
        (
            "src/app/shell/demo_workspace.cpp",
            "kMaxWalkEntries",
            "demo_walk_entries",
            "4096u",
            4096,
            "Maximum file count in a demo workspace scan.",
        ),
        (
            "src/app/builder/demo_files.cpp",
            "kMaxCheckedEntries",
            "demo_walk_entries",
            "4096",
            4096,
            "",
        ),
        (
            "src/app/alive/load_log.cpp",
            "kMaxLineBytes",
            "load_line_bytes",
            "1024 * 1024",
            1 << 20,
            "Maximum byte count per load log line.",
        ),
        (
            "src/runtime/blueprint_runtime/blueprint_runtime.cpp",
            "kForeignSourcePreviewMaxBytes",
            "source_preview_bytes",
            "16384",
            16384,
            "Maximum byte count in an external source preview.",
        ),
        (
            "src/runtime/interface_engine/ui_vm_graphics.cpp",
            "kCanvasMaxDimension",
            "canvas_max_dimension",
            "16384.0f",
            16384.0,
            "Maximum canvas dimension in pixels.",
        ),
        (
            "src/runtime/live/ui_scene_host.cpp",
            "kMaxViewportTargetPx",
            "viewport_target_px",
            "8192",
            8192,
            "Maximum viewport dimension in pixels.",
        ),
        (
            "src/runtime/live/ui_scene_host.cpp",
            "kMaxCachedViewports",
            "piece_ui_scene_views_max",
            "32",
            32,
            "",
        ),
        (
            "src/runtime/live/ui_scene_host.cpp",
            "kImmediatePickCap",
            "immediate_pick_count",
            "65536",
            65536,
            "Maximum number of immediate selections.",
        ),
        (
            "src/runtime/renderer/metal_renderer.mm",
            "kMaxLoggedFrameErrors",
            "frame_error_reports",
            "8",
            8,
            "Maximum number of frame error reports.",
        ),
    ):
        bind(f, key, value, summary, f"{name} = [{old}]", reason=FRAME, kind="tuning")
    for kind, mib in (
        ("PieceJson", 4),
        ("DataJson", 64),
        ("StateJson", 4),
        ("AudioJson", 1),
        ("Base64", 32),
    ):
        bind(
            "web/wasm/src/web_interface_engine.cpp",
            "wasm_" + kind.lower() + "_bytes",
            mib << 20,
            f"Maximum byte count in a browser {kind} input.",
            f"kMax{kind}Bytes = [{mib}u << 20]",
            reason=FRAME,
            kind="input_safety",
        )
    base = Path("examples/mnist/pieces")
    for piece, name, value, summary in (
        (
            "mnist_class_axes",
            "MAX_DIGITS",
            512,
            "Number of probe digits in a projection.",
        ),
        (
            "morph_boundary_stage",
            "ROWS_PER_FRAME",
            15,
            "Maximum number of new rows in a stage.",
        ),
        ("morph_boundary_stage", "COARSE_COUNT", 15, "Rows in the coarse sweep."),
        ("morph_boundary_stage", "FINE_ONE_COUNT", 12, "Rows in the first refinement."),
        (
            "morph_boundary_stage",
            "FINE_TWO_COUNT",
            11,
            "Rows in the last refinement before the final row.",
        ),
    ):
        for path in sorted(base.glob(piece + "/*/ui.luau")):
            f = str(path)
            text = sources.get(f, path.read_text())
            expr = f"local {name} = {value}"
            if expr not in text:
                continue
            start, end = markers(f)
            if start in text and text.index(start) > text.index(expr):
                block = text[text.index(start) : text.index(end) + len(end)]
                change(f, block + "\n", "")
                change(f, expr, block + "\n" + expr)
            local(
                f,
                "mnist_" + name.lower(),
                name,
                value,
                summary,
                "The stock MNIST probe publishes 512 digits per sample."
                if name == "MAX_DIGITS"
                else FRAME,
                expr,
            )
            change(
                f,
                next(l for l in sources[f].splitlines(True) if l.startswith(expr)),
                "",
            )


def pending():
    global registry
    change(
        "sdk/python/caliper/_net_native.py",
        "end = time.monotonic() + 1.0",
        "end = time.monotonic() + _limits.PY_CLOSE_FLUSH_TIMEOUT_S",
    )
    discard("web_hover_rate_hz")
    bind("web/src/element.ts", "wire_control_rate_hz", 30, "", "HOVER_MS = 1000 / [30]")
    for key, directive in (
        ("head", "client_header_timeout"),
        ("body", "client_body_timeout"),
        ("write", "send_timeout"),
        ("drain", "lingering_time"),
        ("drain_idle", "lingering_timeout"),
    ):
        index = registry.index(
            "source = ", registry.index(f"[limit.command_server_{key}_timeout_ms]")
        )
        registry = (
            registry[:index]
            + f'source = "nginx 1.28.0 default for {directive} in ngx_http_core_module."'
            + registry[registry.index("\n", index) :]
        )
    # Entries with no measured or published basis retain the dependency that
    # will replace them. Do not turn their old descriptions into justifications.
    for reason, names in (
        (
            JOB,
            """progress_watchdog_default acp_silence_watchdog mcp_silence_watchdog query_silence_watchdog probe_silence_watchdog login_shell_timeout_ms subprocess_run_timeout_ms mcp_command_approval_timeout_ms api_approval_wait_ms api_command_timeout_ms api_frame_timeout_ms events_wait_default_s events_wait_max_s runner_start_limit_s python_loader_default_timeout_s python_loader_max_timeout_s agent_probe_silence_watchdog py_watchdog_default_silence agent_api_call_timeout_s agent_probe_list_timeout_s agent_retry_backoff_cap_s agent_provider_http_timeout_s demo_git_probe_timeout_ms instrument_service_call_timeout_ms""",
        ),
        (
            END,
            """acp_cancel_timeout_ms acp_kill_grace_ms subprocess_kill_grace_ms mcp_connect_timeout_ms api_launch_code_life_ms hub_ended_session_ttl_ms job_shutdown_deadline_ms runner_kill_grace_s runner_drain_ms preview_idle_timeout_ms live_net_attach_wait_ms live_net_stop_flush_ms live_net_backoff_first_ms live_net_backoff_max_ms live_net_poll_ms acp_jsonrpc_poll_ms py_flush_timeout_s py_close_flush_timeout_s py_net_close_final_s py_net_shutdown_wait_s py_net_wait_connected_s py_managed_flush_s py_programs_idle_poll_s agent_acp_shutdown_grace_s agent_close_wait_s agent_api_connect_timeout_s agent_probe_connect_timeout_s web_shared_socket_release_ms py_managed_parent_poll_s py_net_pump_poll_ms py_net_pump_idle_ms py_interp_memory_check_interval_s agent_probe_heartbeat_interval_s web_socket_watchdog_poll_ms""",
        ),
        (
            FRAME,
            """vulkan_timeline_wait_ns app_capture_timeout_s undo_merge_window_ms app_command_frame_budget_ms telemetry_feed_period_ms live_pending_retry_ms live_picker_refresh_ms metrics_catalog_refresh_ms approval_cards_read_interval_s live_controls_result_show_s live_controls_notice_show_s web_docs_embed_ready_deadline_ms web_error_notice_clear_ms py_cadence_floor_s py_net_ring_idle_intervals_s web_docs_embed_health_poll_ms instrument_service_refresh_ms""",
        ),
        (
            END,
            """agent_probe_cache_ttl_s agent_capability_cache_ttl_s
            agent_ollama_keep_alive metal_precompiled_cache_max resolve_cache_max_entries
            resolve_cache_max_bytes py_dataview_compiled_cache py_dataview_index_cache
            py_interp_index_cache_features agent_capability_cache_max_entries
            agent_capability_cache_max_bytes""",
        ),
        (
            JOB,
            """eval_modules_max eval_waiters_max demo_bundled_files_max_bytes
            instrument_service_message_bytes instrument_service_string_bytes
            instrument_remote_job_entries app_command_max_per_frame program_runtime_share
            program_default_memory_mb agent_tool_retries agent_output_retries
            demo_probe_output_cap_bytes agent_turn_max_requests agent_widget_turn_requests
            agent_widget_turn_tool_calls agent_widget_turn_tokens py_interp_label_batch
            py_interp_label_vocab_chunk py_interp_admission_overhead_bytes
            duckdb_metrics_threads duckdb_artifacts_threads duckdb_data_threads
            duckdb_workspace_threads""",
        ),
        (
            FRAME,
            """piece_ui_pick_mask_bytes_max session_state_max_nodes session_state_max_bytes
            piece_ui_lint_unconditional_plots_max piece_ui_lint_run_mutation_cmds_max
            piece_ui_lint_faders_without_view_max piece_ui_lint_baked_numeric_literals_max
            piece_ui_lint_text_clip_tolerance_px piece_ui_lint_text_overlap_ratio_min
            piece_ui_lint_heap_sample_frames piece_ui_lint_heap_samples
            piece_pick_snapshot_wait_ms instrument_process_frame_input
            instrument_service_log_entries hub_series_retained_ring session_event_ring
            telemetry_feed_ring side_chat_items_ring landing_activity_log_ring
            runner_series_retained_ring frame_log_max_lines frame_log_flush_lines
            history_default_live_depth history_resource_keep_default undo_history_max_steps
            undo_history_max_bytes py_series_retained_ring py_managed_keep_max
            agent_settings_max_rules_shown agent_settings_large_cache_bytes
            program_draw_late_ms program_draw_late_frames program_draw_over_time_window
            frame_watchdog_threshold_frames""",
        ),
    ):
        for name in names.split():
            registry, count = re.subn(
                rf"(\[limit\.{name}\]\nsummary = [^\n]*\nsource = )[^\n]+",
                rf'\g<1>"{reason}"',
                registry,
            )
            if count != 1:
                raise ValueError(name)
    for f in ("src/core/platform/subprocess.cpp", "src/app/builder/agent_settings.cpp"):
        bind(f, "subprocess_kill_grace_ms", 2000, "", "terminate([2000])")
    bind(
        "sdk/python/caliper/_net_scene.py",
        "py_scene_ready_poll_s",
        0.004,
        "Check for a complete scene copy.",
        "wait = [0.004] if wait",
        "min(wait, [0.004])",
        reason=FRAME,
    )
    for suffix, value, description in (
        ("RELEASE_GRACE_MS", 10000, "pause release"),
        ("ORDER_WAIT_MS", 2000, "pause order"),
    ):
        # Retain the public constants for older clients, with no active deadline.
        f = "sdk/c/include/caliper/live_net.h"
        macro = "CALIPER_NET_" + suffix
        key = "legacy_" + suffix.lower()
        register(
            key,
            value,
            "Compatibility constant for " + description + ". No wait uses this value.",
            "Caliper Net 3.1 header compatibility. Older clients import the published constant by name.",
            [(f, macro)],
            "tuning",
        )
        change(
            f,
            next(
                l
                for l in sources.get(f, Path(f).read_text()).splitlines(True)
                if l.startswith("#define " + macro + " ")
            ),
            "",
        )
        bind(
            "sdk/python/caliper/_wire_controls.py",
            key,
            value,
            "",
            suffix + " = [" + ("10_000" if value == 10000 else "2000") + "]",
        )
    # The owners of these sites change them with their event or shutdown path.
    for key, file, pattern, value, summary, reason in (
        (
            "http_poll_ms",
            "src/agent/mcp/loopback_http.cpp",
            r"int wait_ms = (?P<value>\d+);",
            100,
            "Check for cancellation during HTTP transfer.",
            END,
        ),
        (
            "command_parse_s",
            "src/agent/mcp/main.cpp",
            r"seconds > (?P<value>100000)\) return usage_error",
            100000,
            "Stop decimal accumulation before an overflow.",
            JOB,
        ),
        (
            "command_min_s",
            "src/agent/mcp/main.cpp",
            r"seconds < (?P<value>1) \|\|",
            1,
            "Minimum command wait in seconds.",
            JOB,
        ),
        (
            "command_max_s",
            "src/agent/mcp/main.cpp",
            r"seconds > (?P<value>3600)\)",
            3600,
            "Maximum command wait in seconds.",
            JOB,
        ),
        (
            "mcp_stop_poll_ms",
            "src/agent/mcp/server.cpp",
            r"sleep_for\(std::chrono::milliseconds\((?P<value>10)\)\)",
            10,
            "Check for calls to finish after shutdown.",
            END,
        ),
        (
            "mcp_command_min_ms",
            "src/agent/mcp/server.cpp",
            r"command_timeout_ms < (?P<value>1000)\)",
            1000,
            "Reject a shorter command wait.",
            JOB,
        ),
        (
            "api_tick_ms",
            "src/app/api/api_server.cpp",
            r"h\.tick_ms = (?P<value>50);",
            50,
            "Check for an API request.",
            JOB,
        ),
        (
            "session_wait_warning_ms",
            "src/app/builder/app_session.cpp",
            r"cv\.wait_for\(lock, std::chrono::milliseconds\((?P<value>500)\)",
            500,
            "Show a warning before the session joins its last worker.",
            END,
        ),
        (
            "app_probe_s",
            "src/app/main.cpp",
            r"deadline = std::chrono::steady_clock::now\(\) \+ std::chrono::seconds\((?P<value>8)\)",
            8,
            "Probe the interpreter for available modules.",
            JOB,
        ),
        (
            "app_probe_exit_s",
            "src/app/main.cpp",
            r"wait_end = std::chrono::steady_clock::now\(\) \+ std::chrono::seconds\((?P<value>2)\)",
            2,
            "Wait for the interpreter to exit.",
            END,
        ),
        (
            "app_probe_poll_ms",
            "src/app/main.cpp",
            r"proc->wait_for\((?P<value>25),",
            25,
            "Check for a canceled interpreter probe.",
            END,
        ),
        (
            "app_probe_terminate_ms",
            "src/app/main.cpp",
            r"proc->terminate\((?P<value>1000)\)",
            1000,
            "Terminate the interpreter after a probe.",
            END,
        ),
        (
            "producer_copy_poll_us",
            "src/compute/producer/producer_runtime.inc",
            r"sleep_for\(std::chrono::microseconds\((?P<value>20)\)\)",
            20,
            "Probe the producer for a complete copy.",
            FRAME,
        ),
    ):
        registry += f'\n[limit.{key}]\nsummary = "{summary}"\nsource = "{reason}"\nstatus = "active"\nclass = "wait"\nvalue = {value}\ncopies = [\n    {{ file = "{file}", pattern = \'{pattern}\' }},\n]\n'
    for name, prefixes in (
        ("http_poll_ms", ("while (sent < wire.size()) {", "while (!eof) {")),
        (
            "app_probe_terminate_ms",
            (
                "else if (timed_out) {",
                "if (std::chrono::steady_clock::now() >= wait_end) {",
            ),
        ),
    ):
        entry = tomllib.loads(registry)["limit"][name]["copies"][0]
        file, pattern = entry["file"], entry["pattern"]
        old = f"    {{ file = \"{file}\", pattern = '{pattern}' }},\n"
        new = ""
        for prefix in prefixes:
            context = re.escape(prefix).replace(r"\ ", " ")
            context += (
                r"\s*if \(cancelled\(\)\) return [^\n]*\s*"
                if name == "http_poll_ms"
                else r"\s*"
            )
            new += old.replace(pattern, context + pattern)
        registry = registry.replace(old, new)
    tag = "[limit.app_command_frame_budget_ms]"
    idx = registry.index("copies = [\n", registry.index(tag)) + len("copies = [\n")
    registry = (
        registry[:idx]
        + """    { file = "src/app/builder/app_session.cpp", pattern = 'im\\.opt\\.budget_ms = (?P<value>4\\.0);' },
"""
        + registry[idx:]
    )


def futures():
    f = "sdk/python/caliper/_net.py"
    bind(
        f,
        "py_listen_wait_s",
        15,
        "Wait for the listener startup result.",
        "fut.result([15])",
    )
    bind(
        f,
        "py_drain_wait_s",
        3,
        "Wait for the final network drain result.",
        ".result([3])",
    )
    bind(
        f,
        "py_stop_wait_s",
        10,
        "Wait for the listener shutdown result.",
        "fut.result([10])",
    )
    bind(f, "py_close_flush_timeout_s", 1.0, "", "self._drain([1.0])")


def budgets():
    global registry
    cpp = "src/protocol/base/machine_budget.h"
    py = "sdk/python/caliper/_machine_budget.py"
    history = "src/core/session/history.h"
    db = "src/core/stores/duckdb_sizing.h"
    piece = "src/compute/programs/piece.h"
    for file in (cpp, py):
        text = Path(file).read_text()
        if (
            "_limits_gen as _limits" not in text
            and '"protocol/limits.gen.h"' not in text
        ):
            sources[file] = add_import(Path(file), text)

    def parameter(key, file, field, old):
        global registry
        first = registry.index("[limit." + key + "]")
        last = registry.index("\n\n", first)
        entry = registry[first:last]
        if "bindings = [" not in entry:
            entry += "\nbindings = [\n]"
        i = entry.index("\n]", entry.index("bindings = ["))
        entry = (
            entry[:i] + f'\n    {{ file = "{file}", field = "{field}" }},' + entry[i:]
        )
        registry = registry[:first] + entry + registry[last:]
        name = reference(file, key + "_" + field)
        change(file, old[0], old[0].replace(old[1], name, 1))

    for key, cname, pname in (
        ("history_budget", "History", "HISTORY"),
        ("ws_send_queue_budget", "WsQueue", "WS_QUEUE"),
        ("hub_retained_budget", "HubRetained", "HUB_RETAINED"),
        ("hub_client_queue_budget", "HubQueue", "HUB_QUEUE"),
        ("acp_queue_budget", "AcpQueue", None),
        ("control_queue_budget", "ControlQueue", "CONTROL_QUEUE"),
        ("py_interp_memory_budget", "SharedPool", None),
        ("py_managed_keep_bytes", None, "KEEP"),
        ("py_program_output_budget", None, "PROGRAM_OUTPUT"),
    ):
        if cname:
            label = "k" + cname + "BudgetRule{"
            discard_patterns(label.replace("{", r"\{"))
            old = re.search(
                re.escape(label) + r"\s*(\d+\.\d+),\s*(\d+ull << \d+),", sources[cpp]
            )
            parameter(key, cpp, "floor_bytes", (old[0], old[2]))
            parameter(key, cpp, "share", (old[0].split(",")[0] + ",", old[1]))
        if pname:
            label = pname + "_BUDGET_RULE = BudgetShareRule("
            discard_patterns(label.replace("(", r"\("))
            old = re.search(
                re.escape(label) + r"\s*(\d+\.\d+),\s*(\d+ << \d+),", sources[py]
            )
            parameter(key, py, "floor_bytes", (old[0], old[2]))
            parameter(key, py, "share", (old[0].split(",")[0] + ",", old[1]))
    discard_patterns(
        "_HOST_HEADROOM_SHARE = ",
        "_FALLBACK_INTERP_FLOOR_BYTES = ",
        "kHistorySourceBytes",
        "kPublishedBytesMax\\s*=",
        "kSparePoolFloorBytes",
    )
    for key, file, field, old in (
        ("history_budget", history, "floor_bytes", "std::uint64_t(768) << 20"),
        ("history_source_budget", history, "floor_bytes", "std::uint64_t(128) << 20"),
        ("history_resource_budget", piece, "floor_bytes", "512ull << 20"),
        (
            "webgpu_spare_pool_bytes",
            "src/compute/gfx/webgpu_backend.h",
            "floor_bytes",
            "64ull << 20",
        ),
        ("py_interp_memory_budget", py, "share", "0.80"),
        ("py_interp_memory_budget", py, "floor_bytes", "1 << 30"),
    ):
        parameter(key, file, field, (old, old))
    for name in ("Metrics", "Artifacts", "Data", "Workspace"):
        key = "duckdb_" + name.lower() + "_memory"
        label = "k" + name + "DuckDBLimits"
        discard_patterns(label + r"\s*\{")
        old = re.search(
            label + r"\s*\{([.\d]+),\s*(\d+),\s*(\d+),", Path(db).read_text()
        )
        parameter(key, db, "floor_mb", (old[0], old[2]))
        parameter(key, db, "share", (old[0].split(",")[0] + ",", old[1]))
        ceiling = key + "_ceiling_mb"
        register(
            ceiling,
            int(old[3]),
            "Maximum DuckDB memory in decimal megabytes for the "
            + name.lower()
            + " store.",
            JOB,
            [db],
            "tuning",
        )
        line = next(line for line in sources[db].splitlines() if label in line)
        change(db, line, line.replace(old[3], reference(db, ceiling)))
    registry = registry.replace("copies = [\n]\nbindings = [", "bindings = [")
    for key in (
        "history_budget",
        "hub_retained_budget",
        "hub_client_queue_budget",
        "ws_send_queue_budget",
        "control_queue_budget",
        "acp_queue_budget",
        "py_program_output_budget",
        "py_managed_keep_bytes",
        "py_interp_memory_budget",
        "webgpu_spare_pool_bytes",
        "duckdb_metrics_memory",
        "duckdb_artifacts_memory",
        "duckdb_data_memory",
        "duckdb_workspace_memory",
    ):
        first = registry.index('source = "', registry.index("[limit." + key + "]"))
        last = registry.index("\n", first)
        registry = (
            registry[:first]
            + 'source = "'
            + (JOB if key.startswith("duckdb") else FRAME)
            + '"'
            + registry[last:]
        )


def remaining():
    global registry
    f = "src/app/builder/agent_settings.cpp"
    bind(
        f,
        "probe_connect_max_ms",
        250,
        "Connect to the local model service.",
        "lim.connect_timeout_ms = std::min(total, [250])",
        reason=JOB,
    )
    bind(
        f,
        "probe_min_ms",
        50,
        "Minimum duration of a model probe.",
        "std::clamp(timeout_ms, [50],",
        reason=JOB,
    )
    bind(
        f,
        "probe_max_ms",
        5000,
        "Maximum duration of a local probe.",
        "std::clamp(timeout_ms, caliper_limits::kProbeMinMs, [5000])",
        reason=JOB,
    )
    bind(
        f,
        "probe_reap_ms",
        5000,
        "Wait for a probe child to exit.",
        "(timeout_ms, [5000]) :",
        "kProbeReapMs) : [5000]",
        reason=END,
    )
    bind(
        f,
        "agent_capability_cache_max_bytes",
        1048576,
        "",
        "kCacheFile).string(), [1 << 20]",
    )
    bind(
        f,
        "probe_response_bytes",
        1048576,
        "Maximum response size of a local model probe.",
        "lim.max_body_bytes = [1u << 20]",
        reason=JOB,
        kind="input_safety",
    )
    bind(
        f,
        "child_pipe_ms",
        50,
        "Inspect a child pipe for data and cancellation.",
        "&got, [50])",
        "out_open ? 0 : [50]",
        reason=JOB,
    )
    f = "src/agent/acp/acp_client.cpp"
    bind(f, "child_pipe_ms", 50, "", "&got, [50])")
    bind(
        f,
        "acp_flush_ms",
        200,
        "Wait for the last RPC message to leave the process.",
        "peer->flush([200])",
    )
    bind(f, "acp_exit_ms", 1000, "", "options.kill_grace_ms, [1000])")
    bind(
        "src/app/alive/alive_ui.cpp",
        "alive_progress_s",
        1.6,
        "Duration of a progress sweep.",
        "kPeriodSec = [1.6]",
        reason=FRAME,
    )
    bind(
        "src/app/builder/inline_chat_acp.cpp",
        "chat_turn_poll_ms",
        20,
        "",
        "options_.cancel_timeout_ms / [20]",
    )
    bind(
        "src/cli/cli_demo.cpp",
        "demo_cancel_poll_ms",
        50,
        "Check for a canceled demo while the child pipes are quiet.",
        "opts.cancel ? [50] : -1",
    )
    f = "src/core/loaders/db.cpp"
    bind(
        f,
        "query_poll_min_ms",
        5,
        "Minimum wait before a query progress check.",
        "timeout_ms / 4, [5],",
        reason=JOB,
    )
    bind(
        f,
        "query_poll_max_ms",
        50,
        "Maximum wait before a query progress check.",
        "kQueryPollMinMs, [50]",
        reason=JOB,
    )
    bind(
        "src/protocol/net/net_sender.cpp",
        "subscription_min_hz",
        1e-3,
        "Lower bound of a subscription rate.",
        "std::max(max_rate, [1e-3])",
        reason=FRAME,
        kind="tuning",
    )
    bind(
        "src/protocol/net/ws.cpp",
        "socket_poll_max_ms",
        1 << 30,
        "Maximum finite interval passed to poll.",
        "deadline - now, [1u << 30]",
        reason=END,
    )
    for file in (
        "src/core/platform/feed_provider_mac.mm",
        "src/core/platform/feed_provider_win.cpp",
    ):
        bind(file, "feed_stop_poll_ms", 20, "", "kPeriodMs / [20]")
    f = "src/core/session/session_blueprint.cpp"
    bind(
        f,
        "gesture_step_min_s",
        0.001,
        "Minimum gesture replay time step.",
        "1.0 / 60.0), [0.001],",
        reason=FRAME,
    )
    bind(
        f,
        "gesture_step_max_s",
        1.0,
        "Maximum gesture replay time step.",
        "kGestureStepMinS, [1.0]",
        reason=FRAME,
    )
    for file in (f, "src/core/session/session.h"):
        bind(file, "wire_default_rate_hz", 60, "", "1.0 / [60.0]")
    bind(
        "src/runtime/interface_engine/ui_anim.cpp",
        "animation_settle_s",
        1e-9,
        "Tolerance at the end of an animation.",
        "kSettleTimeTolerance = [1e-9]",
        reason="A nanosecond is one tick of the animation clock expressed in seconds.",
    )
    p = "sdk/python/caliper/"
    bind(
        p + "_net_ring.py",
        "py_tick_slack_s",
        0.001,
        "Slack for an offer to join a network tick.",
        "tick * 1.01 else [0.001]",
        reason=FRAME,
    )
    for file in (p + "__init__.py", p + "_inproc.py"):
        bind(file, "py_default_rate_hz", 60.0, "", "fps: float = [60.0]")
    bind(p + "_inproc.py", "py_default_rate_hz", 60.0, "", "if sync else [60.0]")
    bind(
        "sdk/python/src/_native.mm",
        "py_event_slice_s",
        0.1,
        "",
        '"signal_check"_a = [0.1]',
    )
    bind(
        "sdk/python/src/_native.mm",
        "py_retire_probes",
        2000,
        "Probes before the native bridge abandons a previous payload.",
        "i < [2000];",
        reason=FRAME,
        kind="tuning",
    )
    f = "examples/mnist/train.cpp"
    local(
        f,
        "mnist_linger_s",
        "MNIST_LINGER_SECONDS",
        3.0,
        "Keep the last training frame on screen.",
        FRAME,
        "#include",
    )
    change(f, "!is_hidden) ? 3.0", "!is_hidden) ? MNIST_LINGER_SECONDS")
    local(
        f,
        "mnist_hub_min_s",
        "MNIST_HUB_MIN_SECONDS",
        5.0,
        "Minimum wait for a hub connection.",
        END,
        "#include",
    )
    change(
        f, "(std::max)(5.0, args.wait)", "(std::max)(MNIST_HUB_MIN_SECONDS, args.wait)"
    )
    f = p + "examples/mnist.py"
    bind(f, "mnist_linger_s", 3.0, "", '"--linger", type=float, default=[3.0]')
    bind(f, "mnist_wait_s", 120.0, "", '"--wait", type=float, default=[120.0]')
    bind(f, "mnist_attach_s", 15.0, "", "sess.wait_attached([15.0])")
    registry = registry.replace(
        'value = "64 KiB"\ncopies = [\n    { file = "sdk/python/caliper/agent/caliper_api.py", pattern = \'^MAX_API_FILE_BYTES',
        'value = 65536\ncopies = [\n    { file = "sdk/python/caliper/agent/caliper_api.py", pattern = \'^MAX_API_FILE_BYTES',
    )
    bind(
        "src/agent/mcp/api_file.cpp",
        "agent_api_file_max_bytes",
        65536,
        "",
        "read_small_file(path, [64u << 10],",
    )


def main():
    for group in sys.argv[1:]:
        {
            "budgets": budgets,
            "remaining": remaining,
            "sdk": sdk,
            "futures": futures,
            "pending": pending,
            "sizes": sizes,
            "views": views,
            "host": host,
        }[group]()
    tomllib.loads(registry)
    for file, text in sources.items():
        Path(file).write_text(text)
    REGISTRY.write_text(registry)


if __name__ == "__main__":
    main()
