"""Actual offline MCP commands through the native run connection and fixture service."""
from contextlib import ExitStack
import json
import os
from pathlib import Path
import subprocess
import threading

import pytest
import caliper
from caliper import _controls
from caliper.interp._service import register_service, unregister_service
from process_end import end_processes
from .test_service import actual


@pytest.mark.parametrize("actual", [8.0], indirect=True)
def test_offline_command_sidecar(actual, tmp_path, monkeypatch):
    host = os.environ.get("CALIPER_INTERPRET_HOST")
    mcp = os.environ.get("CALIPER_MCP_EXE")
    if not host or not mcp:
        pytest.skip("Set CALIPER_INTERPRET_HOST and CALIPER_MCP_EXE to built targets.")
    assert os.environ.get("CALIPER_AGENT_OFFLINE") == "1"
    monkeypatch.setenv("CALIPER_SESSION", "0")
    monkeypatch.setenv("CALIPER_NETIO", "1")
    monkeypatch.setenv("CALIPER_DATA_DIR", str(tmp_path / "data"))
    controls = _controls.Controls()
    monkeypatch.setattr(_controls, "CONTROLS", controls)
    monkeypatch.setattr(caliper, "_CTL", controls)
    done = threading.Event()
    failures = []

    def boundary():
        try:
            while not done.is_set():
                with controls.cond:
                    controls.cond.wait_for(lambda: actual.pending or done.is_set())
                if actual.pending:
                    controls.step()
        except BaseException as exc:
            failures.append(exc)

    worker = threading.Thread(target=boundary, name="interpret-fixture-boundary")

    def stop_worker():
        done.set()
        with controls.cond:
            controls.cond.notify_all()
        if worker.ident is not None:
            worker.join()
            assert not worker.is_alive(), "The fixture boundary thread did not stop."

    def stop_process(process):
        end_processes(process)

    from caliper._net import current_server
    assert current_server() is None, "The fixture requires an isolated server."

    def close_server():
        # serve() can create the server before a later stream-file failure.
        server = current_server()
        if server is not None:
            server.close()

    with ExitStack() as cleanup:
        register_service(actual, controls=controls)
        cleanup.callback(unregister_service, actual, controls=controls)
        cleanup.callback(stop_worker)
        cleanup.callback(close_server)
        server = caliper.serve(port=0, control=True)
        worker.start()
        log = cleanup.enter_context((tmp_path / "host.log").open("w"))
        host_process = subprocess.Popen([host, server._control_stream_url, str(tmp_path / "workspace"), str(tmp_path / "api")],
                                        stdout=subprocess.PIPE, stderr=log, text=True)
        cleanup.callback(stop_process, host_process)

        assert host_process.stdout.readline().strip() == "ready"
        sidecar = subprocess.Popen([mcp, "--api-file", str(tmp_path / "api" / "api.json")],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, text=True)
        cleanup.callback(stop_process, sidecar)
        counter = 0

        def tool(name, params):
            nonlocal counter
            counter += 1
            meta = {"io.modelcontextprotocol/protocolVersion": "2026-07-28",
                    "io.modelcontextprotocol/clientCapabilities": {},
                    "io.modelcontextprotocol/clientInfo": {"name": "fixture-test", "version": "1"}}
            sidecar.stdin.write(json.dumps({"jsonrpc": "2.0", "id": counter, "method": "tools/call",
                                           "params": {"_meta": meta, "name": name.replace(".", "_"), "arguments": params}}) + "\n")
            sidecar.stdin.flush()
            while True:
                line = sidecar.stdout.readline()
                assert line, (tmp_path / "host.log").read_text()
                message = json.loads(line)
                if message.get("id") == counter:
                    assert "result" in message, message
                    return message["result"]

        def complete(name, params, needs_approval=False):
            reply = tool(name, params)
            if needs_approval:
                # The fixture host grants the card.
                assert reply.get("isError"), reply
                error = json.loads(reply["content"][0]["text"])["error"]
                assert error["code"] == "command.needs_approval"
                approval = error["approval"]
                # Read from the start because the host can answer before the first read.
                position = {}
                while True:
                    page = tool("events.wait", {**position, "kinds": ["approval"], "follow": True})
                    assert not page.get("isError"), page
                    events = page["structuredContent"]
                    position = {"cursor": events["cursor"], "session": events["session"]}
                    decision = next((e for e in events["events"] if e["approval"] == approval
                                     and e["state"] != "requested"), None)
                    if decision is not None:
                        assert decision["state"] == "allowed", decision
                        break
                reply = tool("approval.result", {"approval": approval})
                assert not reply.get("isError"), reply
                response = reply["structuredContent"]["response"]
                assert response["ok"], response
                result = response["result"]
            else:
                assert not reply.get("isError"), reply
                result = reply["structuredContent"]
            while result["pending"]:
                reply = tool(name, {"request_id": result["request_id"]})
                assert not reply.get("isError"), reply
                result = reply["structuredContent"]
            return result["result"]

        assert complete("feature.dictionary", {})["metadata"]["layers"] == 2
        feature = int(actual.index.counts[0].argmax())
        assert complete("feature.show", {"layer": 0, "feature": feature})["feature"] == feature
        examples = complete("feature.examples", {"layer": 0, "feature": feature})
        assert len(examples["examples"]) == 16
        assert len(examples["examples"][0]["tokens"]) == 33
        table_path = Path(__file__).resolve().parents[3] / "src/core/commands/command_table.json"
        table = json.loads(table_path.read_text(encoding="utf-8"))
        trace_cmd_row = next(
            cmd
            for cmd in table["commands"]
            if cmd["name"].startswith("trace.")
            and "node_threshold" in cmd["args"]["properties"]
            and "edge_threshold" in cmd["args"]["properties"]
        )
        trace_cmd = trace_cmd_row["name"]
        trace_props = trace_cmd_row["args"]["properties"]
        expected_node = float(trace_props["node_threshold"]["default"])
        expected_edge = float(trace_props["edge_threshold"]["default"])

        # Only the trace changes the run, thus only the trace needs consent.
        trace = complete(
            trace_cmd,
            {"prompt": "AB", "max_targets": 32, "max_nodes": 64, "max_edges": 128},
            needs_approval=True,
        )
        assert trace["state"] == "done"
        assert trace["settings"]["node_threshold"] == expected_node
        assert trace["settings"]["edge_threshold"] == expected_edge
        assert "show_more" not in trace["settings"]
        assert tool(trace_cmd, {"prompt": "AB", "show_more": True})["isError"]
        status = complete("trace.status", {})
        assert status["state"] == "done"
        assert status["settings"]["node_threshold"] == expected_node
        assert status["settings"]["edge_threshold"] == expected_edge
        assert "show_more" not in status["settings"]
        graph = complete("trace.read", {"node_limit": 256, "edge_limit": 256})
        assert graph["settings"]["node_threshold"] == expected_node
        assert graph["settings"]["edge_threshold"] == expected_edge
        assert "show_more" not in graph["settings"]
        feature_node = next(i for i, node in enumerate(graph["nodes"]) if node["kind"] == "feature")
        selected = complete("feature.examples", {"node": feature_node})
        assert selected["feature"] == graph["nodes"][feature_node]["feature"]
        from caliper.interp._publish import _resolve
        assert _resolve("examples.label_text").shape == (400, 16)
        assert _resolve("trace.node_i").shape == (512, 4)
        assert tool("trace.read", {"node_limit": 257})["isError"]
        # Remove every owner of the dictionary before the missing-resource query.
        actual.dictionary = None
        actual.index = None
        actual.tracer = None
        reply = tool("feature.dictionary", {})
        while not reply.get("isError"):
            assert reply["structuredContent"]["pending"]
            reply = tool("feature.dictionary", {"request_id": reply["structuredContent"]["request_id"]})
        error = json.loads(reply["content"][0]["text"])["error"]
        assert error["code"] == "interpret.missing_dictionary"
        assert not failures


@pytest.mark.parametrize("stage", ["serve", "process"])
def test_sidecar_start_failure_releases_resources(actual, tmp_path, monkeypatch, stage):
    from caliper._net import current_server
    if stage == "serve":
        original = caliper.serve
        def fail(*args, **kwargs):
            original(*args, **kwargs)
            raise RuntimeError("fixture startup failure")
        monkeypatch.setattr(caliper, "serve", fail)
    else:
        def fail(*args, **kwargs):
            raise RuntimeError("fixture startup failure")
        monkeypatch.setattr(subprocess, "Popen", fail)
    with pytest.raises(RuntimeError, match="fixture startup failure"):
        test_offline_command_sidecar(actual, tmp_path, monkeypatch)
    assert current_server() is None
    assert not any(t.name == "interpret-fixture-boundary" and t.is_alive() for t in threading.enumerate())
    assert actual.closed
