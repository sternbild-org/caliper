// The JSON-RPC peer alone, over an in-process pipe pair. One side is a peer;
// the other is either a second peer or the raw channel, so a test can write
// any bytes at all.
#include <agent/acp/jsonrpc.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <thread>
#include <vector>


using namespace caliper_builder::acp;
using caliper_builder::Error;
using nlohmann::json;

namespace {

void write_raw(ByteChannel& ch, const std::string& text) {
    std::size_t done = 0;
    while (done < text.size()) {
        std::size_t n = 0;
        const IoStatus st = ch.write(text.data() + done, text.size() - done, &n, -1);
        REQUIRE(st == IoStatus::ok);
        done += n;
    }
}

// Reads one line from a raw channel.
std::string read_line(ByteChannel& ch) {
    std::string line;
    char c = 0;
    for (;;) {
        std::size_t got = 0;
        const IoStatus st = ch.read(&c, 1, &got, -1);
        if (st == IoStatus::ok) {
            if (c == '\n') return line;
            line += c;
        } else {
            break;
        }
    }
    return line;
}

struct Faults {
    std::mutex m;
    std::vector<Error> list;
    void add(const Error& e) {
        std::lock_guard<std::mutex> lock(m);
        list.push_back(e);
    }
    int count(const std::string& code) {
        std::lock_guard<std::mutex> lock(m);
        int n = 0;
        for (const auto& e : list) n += e.code == code;
        return n;
    }
};

}  // namespace

TEST_CASE("two peers call, notify and answer each other") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    JsonRpcPeer b(std::move(pair.b));
    std::atomic<int> notes{0};
    b.on_request("echo", [&](const json& id, const json& params) { b.respond(id, params); });
    b.on_request("fail", [&](const json& id, const json&) {
        b.respond_error(id, rpc_code::invalid_params, "bad params", json{{"field", "x"}});
    });
    b.on_notification("note", [&](const json& p) { notes += p.value("n", 0); });
    a.start();
    b.start();

    RpcResult r = a.call_sync("echo", json{{"text", "line one\nline two"}, {"n", 3}}, 0);
    REQUIRE(r.ok());
    CHECK(r.result["text"] == "line one\nline two");
    CHECK(r.result["n"] == 3);

    r = a.call_sync("fail", json::object(), 0);
    CHECK(r.error.code == "rpc.remote_error");
    CHECK(r.rpc_code == rpc_code::invalid_params);
    CHECK(r.error.message == "bad params");
    CHECK(r.error.where == "fail");
    CHECK(r.error_data["field"] == "x");

    r = a.call_sync("no_such_method", json::object(), 0);
    CHECK(r.error.code == "rpc.remote_error");
    CHECK(r.rpc_code == rpc_code::method_not_found);

    CHECK(a.notify("note", json{{"n", 2}}).ok());
    CHECK(a.notify("note", json{{"n", 5}}).ok());
    CHECK(a.notify("unknown_note", json{{"n", 100}}).ok());
    // The echo follows the notifications on the same stream.
    REQUIRE(a.call_sync("echo", json::object(), 0).ok());
    CHECK(notes == 7);
}

TEST_CASE("a handler may answer later from another thread") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    JsonRpcPeer b(std::move(pair.b));
    std::promise<json> request;
    std::promise<RpcResult> reply;
    b.on_request("later", [&](const json& id, const json&) { request.set_value(id); });
    a.start();
    b.start();
    a.call_async("later", json::object(), 0, [&](RpcResult r) { reply.set_value(std::move(r)); });
    const auto id = request.get_future().get();
    b.respond(id, json{{"answer", 42}});
    CHECK(reply.get_future().get().result["answer"] == 42);
    b.close();
    a.close();
}

TEST_CASE("calls time out, deadlines move and late answers are reported") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    std::promise<Error> fault;
    a.on_fault([&](const Error& e) { fault.set_value(e); });
    JsonRpcPeer b(std::move(pair.b));
    std::promise<json> slow;
    std::promise<void> pending;
    b.on_request("slow", [&](const json& id, const json&) { slow.set_value(id); });
    b.on_request("pending", [&](const json&, const json&) { pending.set_value(); });
    a.start();
    b.start();

    // Use the reader's poll period as the silence interval. Expiry must not precede it.
    const int timeout_ms = JsonRpcOptions{}.poll_ms;
    const auto start = std::chrono::steady_clock::now();
    RpcResult r = a.call_sync("slow", json::object(), timeout_ms);
    CHECK(r.error.code == "rpc.timeout");
    CHECK(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(timeout_ms));

    b.respond(slow.get_future().get(), json::object());
    CHECK(fault.get_future().get().code == "rpc.unknown_response");

    // Only a pending call accepts a new deadline.
    std::promise<RpcResult> reply;
    const auto id = a.call_async("pending", json::object(), 0, [&](RpcResult result) {
        reply.set_value(std::move(result));
    });
    REQUIRE(id > 0);
    pending.get_future().get();
    REQUIRE(a.set_call_timeout(id, timeout_ms));
    CHECK(reply.get_future().get().error.code == "rpc.timeout");
    CHECK_FALSE(a.set_call_timeout(id, timeout_ms));
    // Stop the handlers before the state they write to goes away.
    b.close();
    a.close();
}

TEST_CASE("closing fails pending calls and refuses new ones") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    auto a = std::make_unique<JsonRpcPeer>(std::move(pair.a));
    JsonRpcPeer b(std::move(pair.b));
    std::promise<void> pending;
    b.on_request("never", [&](const json&, const json&) { pending.set_value(); });
    std::atomic<int> closes{0};
    Error close_reason;
    a->on_close([&](const Error& e) {
        close_reason = e;
        ++closes;
    });
    a->start();
    b.start();
    std::atomic<bool> done{false};
    RpcResult got;
    a->call_async("never", json::object(), 0, [&](RpcResult r) {
        got = std::move(r);
        done = true;
    });
    pending.get_future().get();
    a->close();
    CHECK(done.load());
    CHECK(got.error.code == "rpc.closed");
    CHECK(closes == 1);
    CHECK(a->closed());
    CHECK(a->notify("x", json::object()).code == "rpc.closed");
    RpcResult after = a->call_sync("never", json::object(), 100);
    CHECK(after.error.code == "rpc.closed");
    a->close();  // twice is harmless
    CHECK(closes == 1);
    a.reset();
}

TEST_CASE("the other side closing ends the connection") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    std::promise<void> closed;
    std::atomic<bool> failed{false};
    a.on_close([&](const Error&) { closed.set_value(); });
    a.start();
    a.call_async("pending", json::object(), 0, [&](RpcResult r) { failed = r.error.code == "rpc.closed"; });
    pair.b->close_write();
    pair.b.reset();
    closed.get_future().get();
    CHECK(failed.load());
}

TEST_CASE("calls fail only after the disconnect handler, also a call made in it") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    std::vector<std::string> order;   // written on the reader thread, read after the close handler
    std::promise<void> closed;
    const auto failed = [&](const char* name) {
        return [&order, name](RpcResult r) { order.push_back(name + (" " + r.error.code)); };
    };
    a.on_disconnect([&](const Error& reason) {
        a.call_async("late", json::object(), 0, failed("late"));
        order.push_back(reason.message);
    });
    a.on_close([&](const Error&) { closed.set_value(); });
    a.start();
    a.call_async("pending", json::object(), 0, failed("pending"));
    // The input of the other side stays open. A failed write would also end the connection, with another reason.
    pair.b->close_write();
    closed.get_future().get();
    CHECK(order == std::vector<std::string>{"The other side closed its output.", "pending rpc.closed", "late rpc.closed"});
}

TEST_CASE("a last line without a newline is read at the end of file") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    std::promise<int> got;
    a.on_notification("n", [&](const json& p) { got.set_value(p.value("v", 0)); });
    a.start();
    write_raw(*pair.b, R"({"jsonrpc":"2.0","method":"n","params":{"v":7}})");
    pair.b->close_write();
    CHECK(got.get_future().get() == 7);
}

TEST_CASE("hostile lines are dropped and reported, and the peer carries on") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcOptions opt;
    opt.max_message_bytes = 1000;
    opt.max_depth = 32;
    JsonRpcPeer a(std::move(pair.a), opt);
    Faults faults;
    a.on_fault([&](const Error& e) { faults.add(e); });
    std::promise<void> good;
    a.on_notification("good", [&](const json&) { good.set_value(); });
    a.start();
    ByteChannel& raw = *pair.b;

    write_raw(raw, "{not json\n");
    write_raw(raw, "\xff\xfe{\"a\":1}\n");
    write_raw(raw, "42\n");
    write_raw(raw, "[{\"jsonrpc\":\"2.0\",\"method\":\"good\"}]\n");
    write_raw(raw, "{\"jsonrpc\":\"1.0\",\"method\":\"good\"}\n");
    write_raw(raw, "{\"method\":\"good\"}\n");
    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":1.5,\"method\":\"good\"}\n");
    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":{\"x\":1},\"method\":\"good\"}\n");
    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"method\":\"good\",\"params\":\"text\"}\n");
    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":77,\"result\":{}}\n");
    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":\"s\",\"result\":{}}\n");
    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":5,\"result\":{},\"error\":{}}\n");
    write_raw(raw, std::string(40, '[') + std::string(40, ']') + "\n");
    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"method\":\"good\",\"params\":{\"s\":\"" + std::string(5000, 'x') + "\"}}\n");
    write_raw(raw, "\n   \n\r\n");
    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"method\":\"good\"}\r\n");

    good.get_future().get();
    CHECK(faults.count("rpc.parse_error") == 2);
    CHECK(faults.count("rpc.invalid_message") == 8);
    CHECK(faults.count("rpc.unknown_response") == 2);
    CHECK(faults.count("rpc.too_deep") == 1);
    CHECK(faults.count("rpc.message_too_large") == 1);
    CHECK_FALSE(a.closed());
}

TEST_CASE("a request with a bad method or params gets an error answer") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    a.on_request("thing", [&](const json& id, const json&) { a.respond(id, json::object()); });
    a.on_request("throws", [](const json&, const json&) { throw std::runtime_error("boom"); });
    a.start();
    ByteChannel& raw = *pair.b;

    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":7}\n");
    json r = json::parse(read_line(raw));
    CHECK(r["id"] == 1);
    CHECK(r["error"]["code"] == rpc_code::invalid_request);

    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":\"two\",\"method\":\"thing\",\"params\":5}\n");
    r = json::parse(read_line(raw));
    CHECK(r["id"] == "two");
    CHECK(r["error"]["code"] == rpc_code::invalid_params);

    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"absent\"}\n");
    r = json::parse(read_line(raw));
    CHECK(r["error"]["code"] == rpc_code::method_not_found);

    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"throws\"}\n");
    r = json::parse(read_line(raw));
    CHECK(r["error"]["code"] == rpc_code::internal_error);

    write_raw(raw, "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"thing\"}\n");
    r = json::parse(read_line(raw));
    CHECK(r["id"] == 5);
    CHECK(r["result"].is_object());
}

TEST_CASE("an oversized line split across many reads is dropped without keeping it") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcOptions opt;
    opt.max_message_bytes = 4096;
    JsonRpcPeer a(std::move(pair.a), opt);
    Faults faults;
    a.on_fault([&](const Error& e) { faults.add(e); });
    std::promise<void> good;
    a.on_notification("good", [&](const json&) { good.set_value(); });
    a.start();
    std::thread writer([&] {
        const std::string chunk(32 * 1024, 'y');
        for (int i = 0; i < 64; ++i) write_raw(*pair.b, chunk);  // 2 MiB, no newline yet
        write_raw(*pair.b, "\n{\"jsonrpc\":\"2.0\",\"method\":\"good\"}\n");
    });
    writer.join();
    good.get_future().get();
    CHECK(faults.count("rpc.message_too_large") == 1);
}

TEST_CASE("a message written in pieces arrives once") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    std::atomic<int> got{0};
    std::promise<void> closed;
    a.on_close([&](const Error&) { closed.set_value(); });
    a.on_notification("piece", [&](const json& p) { got += p.value("v", 0); });
    a.start();
    const std::string msg = "{\"jsonrpc\":\"2.0\",\"method\":\"piece\",\"params\":{\"v\":1}}\n";
    for (char c : msg) write_raw(*pair.b, std::string(1, c));
    pair.b->close_write();
    closed.get_future().get();
    CHECK(got == 1);
}

TEST_CASE("outgoing messages are single lines and invalid UTF-8 is replaced") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    a.start();
    CHECK(a.notify("text", json{{"s", "one\ntwo\r\nthree"}, {"bad", std::string("\xff\xfe ok")}}).ok());
    const std::string line = read_line(*pair.b);
    CHECK(line.find('\n') == std::string::npos);
    json j = json::parse(line);
    CHECK(j["params"]["s"] == "one\ntwo\r\nthree");
    CHECK(j["params"]["bad"].get<std::string>().find(" ok") != std::string::npos);
}

TEST_CASE("a handler cannot wait for a call on the reader thread") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    JsonRpcPeer b(std::move(pair.b));
    std::atomic<bool> refused{false};
    b.on_request("nested", [&](const json& id, const json&) {
        RpcResult r = b.call_sync("anything", json::object(), 100);
        refused = r.error.code == "rpc.bad_argument";
        b.respond(id, json::object());
    });
    a.start();
    b.start();
    CHECK(a.call_sync("nested", json::object(), 0).ok());
    CHECK(refused.load());
}

TEST_CASE("a peer that stops reading fills the queue, which is then refused") {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcOptions opt;
    opt.max_queued_bytes = 8192;
    opt.max_pending_calls = 2;
    // Fill the pipe before the writer starts. No reader can free space during this test.
    const std::string block(opt.max_queued_bytes, 'z');
    for (;;) {
        std::size_t written = 0;
        const auto status = pair.a->write(block.data(), block.size(), &written, 0);
        if (status == IoStatus::timeout) break;
        REQUIRE(status == IoStatus::ok);
    }
    JsonRpcPeer a(std::move(pair.a), opt);
    a.start();
    // Each message uses more than half of the byte budget, so two cannot fit.
    const json big = {{"s", block.substr(0, opt.max_queued_bytes / 2)}};
    REQUIRE(a.notify("flood", big).ok());
    CHECK(a.notify("flood", big).code == "rpc.queue_full");
    CHECK_FALSE(a.flush(0));

    // The pending-call limit holds as well.
    int refused = 0;
    for (int i = 0; i < 3; ++i)
        a.call_async("c", json::object(), 0, [&](RpcResult r) { refused += r.error.code == "rpc.queue_full"; });
    CHECK(refused >= 1);
    a.close();
}

TEST_CASE("json_nesting_depth ignores brackets inside strings") {
    CHECK(json_nesting_depth("{\"a\":[1,[2]]}", 100) == 3);
    CHECK(json_nesting_depth("\"[[[[\"", 100) == 0);
    CHECK(json_nesting_depth("{\"a\":\"\\\"[[\"}", 100) == 1);
    CHECK(json_nesting_depth(std::string(500, '['), 10) == 11);
}
