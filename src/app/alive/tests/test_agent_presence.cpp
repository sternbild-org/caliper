// Agent activity reflects the current command, chat and pending decisions.

#include "app/alive/agent_presence.h"
#include "app/chat/chat_conversation.h"
#include "core/commands/approval.h"
#include "core/commands/command.h"

#include <doctest/doctest.h>

#include <vector>

using namespace caliper_alive;

TEST_CASE("alive agent presence: strict priority across PendingApproval, ChatItem, and ChatHeader") {
    using caliper_builder::CommandOrigin;
    using caliper_builder::PendingApproval;
    using caliper_host::ChatHeader;
    using caliper_host::ChatItem;

    ChatHeader hdr;
    hdr.agent = "Caliper Builder";
    hdr.state = "no_agent";
    auto snap = summarize_agent_presence(hdr, {});
    CHECK(snap.kind == AgentActivityKind::none);
    CHECK(snap.text.empty());

    hdr.state = "ready";
    snap = summarize_agent_presence(hdr, {});
    CHECK(snap.kind == AgentActivityKind::idle);
    CHECK(snap.text == "Agent idle");
    CHECK_FALSE(snap.active);

    // Active tool call while running uses plain English (never raw command IDs).
    hdr.state = "running";
    std::vector<ChatItem> items;
    ChatItem tool;
    tool.kind = ChatItem::Kind::tool;
    tool.command = "panel.patch";
    tool.tool.status = "in_progress";
    items.push_back(tool);
    snap = summarize_agent_presence(hdr, items);
    CHECK(snap.kind == AgentActivityKind::running_command);
    CHECK(snap.text == "Editing the instrument");
    CHECK(snap.active);

    // Pending approval from CommandOrigin::ui is ignored; agent origin takes priority #1 over active tool!
    PendingApproval ui_pa;
    ui_pa.invocation.name = "run.stop";
    ui_pa.invocation.origin = CommandOrigin::ui;
    snap = summarize_agent_presence(hdr, items, {ui_pa});
    CHECK(snap.kind == AgentActivityKind::running_command);

    PendingApproval agent_pa;
    agent_pa.invocation.name = "run.start";
    agent_pa.invocation.origin = CommandOrigin::agent;
    snap = summarize_agent_presence(hdr, items, {ui_pa, agent_pa});
    CHECK(snap.kind == AgentActivityKind::waiting_approval);
    CHECK(snap.text == "Waiting for approval to start a run");
    CHECK(snap.attention_needed);

    // Unanswered permission ChatItem also triggers waiting_approval in plain words.
    ChatItem perm;
    perm.kind = ChatItem::Kind::permission;
    perm.tool.title = "shell.exec";
    perm.tool.kind = "execute";
    items.push_back(perm);
    snap = summarize_agent_presence(hdr, items);
    CHECK(snap.kind == AgentActivityKind::waiting_approval);
    CHECK(snap.text == "Waiting for approval to run a command");

    // Plain-word mapper covers every Caliper command family and ACP tool kind without echoing raw IDs.
    CHECK(describe_agent_action_plain("panel.patch", "", false) == "Editing the instrument");
    CHECK(describe_agent_action_plain("layout.place", "", true) == "Waiting for approval to edit the instrument");
    CHECK(describe_agent_action_plain("run.start", "", false) == "Starting a run");
    CHECK(describe_agent_action_plain("run.fork", "", true) == "Waiting for approval to start a run");
    CHECK(describe_agent_action_plain("run.pause", "", false) == "Pausing the run");
    CHECK(describe_agent_action_plain("run.pause", "", true) == "Waiting for approval to pause the run");
    CHECK(describe_agent_action_plain("run.stop", "", false) == "Stopping the run");
    CHECK(describe_agent_action_plain("app.stop_instrument", "", true) == "Waiting for approval to stop the run");
    CHECK(describe_agent_action_plain("run.set_param", "", false) == "Adjusting run controls");
    CHECK(describe_agent_action_plain("run.action", "", true) == "Waiting for approval to adjust run controls");
    CHECK(describe_agent_action_plain("program.patch", "", false) == "Editing instrument pieces");
    CHECK(describe_agent_action_plain("piece.save", "", true) == "Waiting for approval to edit instrument pieces");
    CHECK(describe_agent_action_plain("instrument.save", "", false) == "Saving the instrument");
    CHECK(describe_agent_action_plain("instrument.rename", "", true) == "Waiting for approval to save the instrument");
    CHECK(describe_agent_action_plain("blueprint.open", "", false) == "Opening an instrument");
    CHECK(describe_agent_action_plain("app.launch", "", true) == "Waiting for approval to open an instrument");
    CHECK(describe_agent_action_plain("run.eval", "", false) == "Running model checks");
    CHECK(describe_agent_action_plain("trace.run", "", true) == "Waiting for approval to run model checks");
    CHECK(describe_agent_action_plain("intervene.set", "", false) == "Running model checks");
    CHECK(describe_agent_action_plain("data.import", "", false) == "Loading workspace data");
    CHECK(describe_agent_action_plain("loader.run", "", true) == "Waiting for approval to load workspace data");
    CHECK(describe_agent_action_plain("catalog.list", "", false) == "Inspecting the instrument");
    CHECK(describe_agent_action_plain("cursor.get", "", true) == "Waiting for approval to inspect the instrument");
    CHECK(describe_agent_action_plain("cursor.set", "", false) == "Updating the view");
    CHECK(describe_agent_action_plain("history.undo", "", true) == "Waiting for approval to update the view");
    CHECK(describe_agent_action_plain("anything", "edit", false) == "Editing files");
    CHECK(describe_agent_action_plain("anything", "delete", true) == "Waiting for approval to edit files");
    CHECK(describe_agent_action_plain("anything", "read", false) == "Reading files");
    CHECK(describe_agent_action_plain("anything", "search", true) == "Waiting for approval to read files");
    CHECK(describe_agent_action_plain("rm -rf /tmp/x", "execute", false) == "Running a command");
    CHECK(describe_agent_action_plain("rm -rf /tmp/x", "execute", true) == "Waiting for approval to run a command");
    CHECK(describe_agent_action_plain("plan", "think", false) == "Thinking");
    CHECK(describe_agent_action_plain("custom.dotted_id", "", false) == "Working");
    CHECK(describe_agent_action_plain("custom.dotted_id", "", true) == "Waiting for approval");

    // Once answered, falls back to active tool; once tool completes, thought / agent rows govern.
    items.back().answer = "allow";
    items[0].tool.status = "completed";
    ChatItem thought;
    thought.kind = ChatItem::Kind::thought;
    items.push_back(thought);
    snap = summarize_agent_presence(hdr, items);
    CHECK(snap.kind == AgentActivityKind::thinking);
    CHECK(snap.text == "Thinking");

    ChatItem reply;
    reply.kind = ChatItem::Kind::agent;
    items.push_back(reply);
    snap = summarize_agent_presence(hdr, items);
    CHECK(snap.kind == AgentActivityKind::writing_reply);
    CHECK(snap.text == "Writing reply");

    // Stop item closes prior open turn items.
    ChatItem stop_item;
    stop_item.kind = ChatItem::Kind::stop;
    items.push_back(stop_item);
    snap = summarize_agent_presence(hdr, items);
    CHECK(snap.kind == AgentActivityKind::working);

    // Stalled overrides active turn items (except unanswered approval).
    hdr.stalled = true;
    snap = summarize_agent_presence(hdr, items);
    CHECK(snap.kind == AgentActivityKind::stalled);
    CHECK(snap.text == "Agent stalled");

    hdr.stalled = false;
    hdr.state = "needs_login";
    CHECK(summarize_agent_presence(hdr, {}).text == "Agent needs login");
    hdr.state = "exited";
    CHECK(summarize_agent_presence(hdr, {}).text == "Agent exited");
    hdr.state = "failed";
    CHECK(summarize_agent_presence(hdr, {}).text == "Agent failed");
}
