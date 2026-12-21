"""MCP approval events for scripts that need the command output before the next step."""

import json


def command_answer(request, reply: dict) -> dict:
    if not reply.get("isError"):
        return reply
    error = json.loads(reply["content"][0]["text"])["error"]
    if error["code"] != "command.needs_approval":
        return reply

    def read(name, args):
        result = request("tools/call", {"name": name, "arguments": args})["result"]
        if result.get("isError"):
            raise RuntimeError(result["content"][0]["text"])
        return result["structuredContent"]

    # A scripted decision can precede the first read. Take a snapshot to
    # distinguish a completed request from a card that still needs an answer.
    approval = error["approval"]
    while True:
        page = read("events_wait", {"snapshot": True, "kinds": ["approval"]})
        if any(card["approval"] == approval for card in page["events"]):
            while True:
                page = read("events_wait", {"cursor": page["cursor"], "kinds": ["approval"], "follow": True})
                if page["lost"] or any(event["approval"] == approval and event["state"] != "requested"
                                       for event in page["events"]):
                    break
            if page["lost"]:
                continue
        answer = read("approval_result", {"approval": approval})["response"]
        if answer["ok"]:
            return {"isError": False, "structuredContent": answer["result"]}
        error = answer["error"]
        if error["code"] != "command.needs_approval":
            return {"isError": True, "content": [{"type": "text", "text": json.dumps({"error": error})}]}
        approval = error["approval"]
