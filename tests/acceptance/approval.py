"""MCP approval events for scripts that need the command output before the next step."""

import json


def job_end(read, job):
    """Start with a snapshot because the worker can finish before the first read."""
    args = {"snapshot": True, "job": job}
    while True:
        page = read(args)
        if page["lost"]:
            args = {"snapshot": True, "job": job}
            continue
        if not page["events"]:
            raise RuntimeError(f"Job {job} left the tray.")
        for event in page["events"]:
            if event["state"] in ("done", "failed", "cancelled"):
                return event
            if event["state"] == "removed":
                raise RuntimeError(f"Job {job} left the tray.")
        args = {"cursor": page["cursor"], "job": job, "follow": True}


def job_answer(read, response: dict) -> dict:
    if not response.get("ok") or not isinstance(response["result"], dict) or set(response["result"]) != {"job"}:
        return response
    event = job_end(read, response["result"]["job"])
    if event["state"] == "done":
        return {"ok": True, "result": event["result"]}
    return {"ok": False, "error": {"code": event["code"], "message": event["reason"], "where": event["where"]}}


def wait_for_approval(read, approval):
    # A scripted decision can precede the first read. Take a snapshot to
    # distinguish a completed request from a card that still needs an answer.
    while True:
        page = read({"snapshot": True, "kinds": ["approval"]})
        if any(card["approval"] == approval for card in page["events"]):
            while True:
                page = read({"cursor": page["cursor"], "kinds": ["approval"], "follow": True})
                if page["lost"] or any(event["approval"] == approval and event["state"] != "requested"
                                       for event in page["events"]):
                    break
            if page["lost"]:
                continue
        return


def command_answer(request, reply: dict) -> dict:
    def read(name, args):
        result = request("tools/call", {"name": name, "arguments": args})["result"]
        if result.get("isError"):
            raise RuntimeError(result["content"][0]["text"])
        return result["structuredContent"]

    def read_job(args):
        return read("events_wait", args)

    if not reply.get("isError"):
        result = reply.get("structuredContent")
        if not isinstance(result, dict) or set(result) != {"job"}:
            return reply
        answer = job_answer(read_job, {"ok": True, "result": result})
        if answer["ok"]:
            return {"isError": False, "structuredContent": answer["result"]}
        return {"isError": True, "content": [{"type": "text", "text": json.dumps(answer)}]}
    error = json.loads(reply["content"][0]["text"])["error"]
    if error["code"] != "command.needs_approval":
        return reply

    approval = error["approval"]
    while True:
        wait_for_approval(read_job, approval)
        answer = job_answer(read_job, read("approval_result", {"approval": approval})["response"])
        if answer["ok"]:
            return {"isError": False, "structuredContent": answer["result"]}
        error = answer["error"]
        if error["code"] != "command.needs_approval":
            return {"isError": True, "content": [{"type": "text", "text": json.dumps({"error": error})}]}
        approval = error["approval"]
