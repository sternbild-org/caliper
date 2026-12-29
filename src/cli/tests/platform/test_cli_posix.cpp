#include "commands/cli_support.h"
#include "protocol/net/hub.h"
#include "protocol/net/ws_client.h"
#include "stdin_link.h"
#include <arpa/inet.h>
#include <csignal>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

// Not on Windows, which refuses serve before it runs: a Hub opens a socket
// even when it fails before listening (caliper_net_tests in tests/CMakeLists.txt).
TEST_CASE("cli: serve refuses a token file it cannot use, before it listens") {
    TempDir t("serve-refuse");
    CommandLine cl = parse({"serve", "--port", "0"});
    cl.token_file = t.str("missing");
    CliContext ctx;
    std::ostringstream out, err;
    CHECK(run_serve(cl, ctx, out, err) == 1);
    CHECK(err.str().find("cannot read the token file") != std::string::npos);
    std::ofstream(t.str("short")) << "too-short\n";
    fs::permissions(t.str("short"), fs::perms::owner_read | fs::perms::owner_write);
    cl.token_file = t.str("short");
    std::ostringstream out2, err2;
    CHECK(run_serve(cl, ctx, out2, err2) == 1);
    CHECK(err2.str().find("does not start with a session token") != std::string::npos);
    cl.token_file.clear();
    cl.assets_dir = t.str("no-such-folder");
    std::ostringstream out3, err3;
    CHECK(run_serve(cl, ctx, out3, err3) == 1);
    CHECK(err3.str().find("not a folder") != std::string::npos);
    CHECK(out.str().empty());
}
namespace {

// The output of a command. It raises a signal when the command flushes a text with `line`, which is
// the first time at which a reader of the line can send one.
struct SignalAtLine : std::stringbuf {
    std::string line;
    int signal;
    bool sent = false;
    SignalAtLine(std::string text, int number) : line(std::move(text)), signal(number) {}
    int sync() override {
        if (!sent && str().find(line) != std::string::npos) {
            sent = true;
            std::raise(signal);
        }
        return 0;
    }
};

}  // namespace

TEST_CASE("cli: a signal that answers the ready line of serve stops it and removes its hub file") {
    for (const int signal : {SIGTERM, SIGINT}) {
        CAPTURE(signal);
        TempDir t("serve-early-stop");
        CliContext ctx;
        ctx.hub_file = t.str("hub.json");
        SignalAtLine text("stop with Ctrl-C", signal);
        std::ostream out(&text);
        std::ostringstream err;
        CHECK(run_serve(parse({"serve", "--port", "0"}), ctx, out, err) == 0);
        CHECK(text.sent);
        // A failure message never holds the output, which has a token.
        CHECK(text.str().find("hub stopped") != std::string::npos);
        CHECK_FALSE(fs::exists(ctx.hub_file));
    }
}

TEST_CASE("cli: with --allow-control, serve names the file of the link that can control, or says that there is none") {
    TempDir t("serve-control-line");
    const std::string token_file = t.str("token");
    std::ofstream(token_file) << "cli_serve_token-0123456789abcdef\n";
    fs::permissions(token_file, fs::perms::owner_read | fs::perms::owner_write);
    const std::string written = t.str("hub.json");
    const std::string unwritten = token_file + "/hub.json";   // no folder has this name
    struct Case {
        std::string hub_file;
        bool own_token;
        std::string controls;
        std::string warning;   // the end of the error line, after the reason of the failed write
    };
    const Case cases[] = {
        {written, false, "controls from the link in " + written + " are forwarded to the scripts (--allow-control)\n", ""},
        {written, true, "controls from the link in " + written + " are forwarded to the scripts (--allow-control)\n", ""},
        {unwritten, true, "controls from a link with the token in " + token_file + " are forwarded to the scripts (--allow-control)\n",
         "; producers must be given the hub's address\n"},
        {unwritten, false, "controls are not forwarded, because no hub file holds the link that can control\n",
         ". No producer can connect without the hub file. Start the hub with --token-file <file>.\n"},
    };
    for (const Case& c : cases) {
        CAPTURE(c.controls);
        std::vector<const char*> args = {"serve", "--port", "0", "--allow-control"};
        if (c.own_token) args.insert(args.end(), {"--token-file", token_file.c_str()});
        CliContext ctx;
        ctx.hub_file = c.hub_file;
        SignalAtLine text("stop with Ctrl-C", SIGTERM);
        std::ostream out(&text);
        std::ostringstream err;
        CHECK(run_serve(parse(args), ctx, out, err) == 0);
        // A failure message never holds the output, which has a token.
        CHECK(text.str().find("\n" + c.controls + "stop with Ctrl-C\n") != std::string::npos);
        CHECK(err.str() == (c.warning.empty() ? "" : "caliper: cannot write " + c.hub_file + c.warning));
    }
}

TEST_CASE("cli: serve continues without the hub file that it cannot write, and ends when it cannot listen") {
    TempDir t("serve-write-or-listen");
    const std::string token_file = t.str("token");
    std::ofstream(token_file) << "cli_serve_token-0123456789abcdef\n";
    fs::permissions(token_file, fs::perms::owner_read | fs::perms::owner_write);
    caliper_net::HubOptions options;
    options.token = "another_hub_token-0123456789abcdef";
    caliper_net::Hub other(options);
    std::string why;
    REQUIRE_MESSAGE(other.listen(&why), why);
    CliContext ctx;
    ctx.hub_file = token_file + "/hub.json";   // no folder has this name
    const std::string unwritten = "cannot write " + ctx.hub_file;

    SignalAtLine text("stop with Ctrl-C", SIGTERM);
    std::ostream out(&text);
    std::ostringstream err;
    CHECK(run_serve(parse({"serve", "--port", "0", "--token-file", token_file.c_str()}), ctx, out, err) == 0);
    CHECK(err.str().find(unwritten) != std::string::npos);
    CHECK(text.str().find("viewers   http://127.0.0.1:") == 0);
    CHECK(text.str().find(ctx.hub_file) == std::string::npos);

    const std::string busy = std::to_string(other.port());
    std::ostringstream busy_out, busy_err;
    CHECK(run_serve(parse({"serve", "--port", busy.c_str(), "--token-file", token_file.c_str()}), ctx, busy_out, busy_err) == 1);
    CHECK(busy_err.str().find("127.0.0.1:" + busy) != std::string::npos);
    CHECK(busy_err.str().find(unwritten) == std::string::npos);
    CHECK(busy_out.str().empty());
}

namespace {

// A client that says HELLO and collects what the hub sends.
struct HubClient {
    caliper_net::Client c;
    std::vector<caliper_net::wire::Message> got;
    bool open = false, closed = false;
    uint16_t code = 0;
    void poll() {
        for (auto& e : c.poll(-1)) {
            using T = caliper_net::Event::Type;
            if (e.type == T::Open) open = true;
            if (e.type == T::Closed) {
                closed = true;
                code = e.code;
            }
            if (e.type == T::Message) {
                caliper_net::wire::Message m;
                if (caliper_net::wire::decode(e.data.data(), e.data.size(), &m).ok()) got.push_back(m);
            }
        }
    }
    template <typename T>
    const T* find() const {
        for (const auto& m : got)
            if (auto* p = std::get_if<T>(&m)) return p;
        return nullptr;
    }
    bool until(const std::function<bool()>& f) {
        while (!closed && !f()) poll();
        return f();
    }
    void send(const caliper_net::wire::Message& m) {
        std::vector<uint8_t> b;
        REQUIRE(caliper_net::wire::encode(m, &b));
        REQUIRE(c.send(b.data(), b.size()));
        while (!closed && c.queued_bytes()) poll();   // the test then waits for another client
    }
};

}  // namespace

TEST_CASE("cli: --url stdin keeps the input out of startup errors") {
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    if (!exe || !*exe) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE is not set: run the ctest entry caliper_cli_url_stdin");
        return;
    }
    TempDir t("url-stdin");
    const std::string data = t.str("data");
    const StdinLink request{exe, t.path, data};
    request.check({"--url", "-", "--help"}, request.marker, 0, "usage: caliper");
    request.check({"list", "--url=-"}, request.marker, 2, "--url applies only to starting the app and dev");
    request.check({"--url=-", "--api-port", "0"}, request.marker, 2, "--api-port needs --api");
    request.check({"dev", t.str("missing"), "--url=-"}, "", 1, "not a folder");
    request.check_attachment();
}

TEST_CASE("cli: caliper serve runs as a process, serves, stops on SIGTERM and leaves nothing behind") {
    namespace wire = caliper_net::wire;
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    if (!exe || !*exe) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE is not set: run the ctest entry caliper_cli_serve");
        return;
    }
    TempDir t("serve-process");
    const std::string token = "cli_serve_token-0123456789abcdef";
    std::ofstream(t.str("token")) << token << "\n";
    fs::permissions(t.str("token"), fs::perms::owner_read | fs::perms::owner_write);
    const std::string hub_file = t.str("hub.json");

    Proc p;
    REQUIRE(p.start(exe, {"serve", "--port", "0", "--token-file", t.str("token")}, {"CALIPER_HUB_FILE=" + hub_file}));
    REQUIRE_MESSAGE(p.read_until("stop with Ctrl-C"), p.text);
    // viewers   http://127.0.0.1:<port>/ (the link is url in <hub file>)
    const std::string tag = "viewers   http://127.0.0.1:";
    const size_t at = p.text.find(tag);
    REQUIRE(at != std::string::npos);
    const int port = std::atoi(p.text.c_str() + at + tag.size());
    REQUIRE(port > 0);
    CHECK(p.text.find(tag + std::to_string(port) + "/ (the link is url in " + hub_file + ")\n") != std::string::npos);
    CHECK(p.text.find("producers ws://127.0.0.1:" + std::to_string(port) + "/v3/stream") != std::string::npos);
    // The hub file: owner only, with the address and the token.
    REQUIRE(fs::exists(hub_file));
    CHECK((fs::status(hub_file).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
    std::ifstream hf(hub_file);
    const std::string hub_text((std::istreambuf_iterator<char>(hf)), std::istreambuf_iterator<char>());
    CHECK(hub_text.find("\"token\":\"" + token + "\"") != std::string::npos);
    CHECK(hub_text.find("\"port\":" + std::to_string(port)) != std::string::npos);
    CHECK(hub_text.find("\"url\":\"http://127.0.0.1:" + std::to_string(port) + "/?token=" + token + "\"") != std::string::npos);

    const std::string url = "ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=" + token;
    std::string err;
    HubClient producer, viewer;
    REQUIRE(producer.c.connect(url, &err));
    REQUIRE(producer.until([&] { return producer.open; }));
    wire::Hello ph;
    ph.role = CALIPER_NET_ROLE_PRODUCER;
    ph.session = wire::Identity{"cli-session", "train.py", 77, 1}.to_json();
    producer.send(ph);
    REQUIRE(producer.until([&] { return producer.find<wire::Welcome>() != nullptr; }));
    CHECK(producer.find<wire::Welcome>()->role == CALIPER_NET_ROLE_HUB);
    REQUIRE(viewer.c.connect(url, &err));
    REQUIRE(viewer.until([&] { return viewer.open; }));
    wire::Hello vh;
    vh.role = CALIPER_NET_ROLE_VIEWER;
    viewer.send(vh);
    REQUIRE(viewer.until([&] {
        auto* s = viewer.find<wire::Sessions>();
        return s && s->list.size() == 1 && viewer.find<wire::Views>();
    }));
    CHECK(viewer.find<wire::Sessions>()->list[0].identity.id == "cli-session");
    REQUIRE(p.read_until("session cli-session started"));

    p.stop();
    REQUIRE(viewer.until([&] { return viewer.closed; }));
    REQUIRE(producer.until([&] { return producer.closed; }));
    REQUIRE(viewer.find<wire::Bye>());
    CHECK(viewer.find<wire::Bye>()->reason == CALIPER_NET_BYE_SHUTDOWN);
    CHECK(viewer.code == CALIPER_NET_CLOSE_GOING_AWAY);
    REQUIRE(producer.find<wire::Bye>());
    CHECK(producer.code == CALIPER_NET_CLOSE_GOING_AWAY);
    CHECK(p.wait() == 0);
    CHECK(p.text.find("hub stopped") != std::string::npos);
    CHECK(p.text.find(token) == std::string::npos);   // the token of a file goes to no output

    // Nothing left: no hub file, nothing listening on the port.
    CHECK_FALSE(fs::exists(hub_file));
    for (const auto& e : fs::directory_iterator(t.path))
        CHECK_MESSAGE(e.path().filename() == "token", e.path().string());
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    CHECK(::connect(fd, (sockaddr*)&a, sizeof a) != 0);
    ::close(fd);

    // A token file other users can read is refused, and nothing is written.
    fs::permissions(t.str("token"), fs::perms::owner_read | fs::perms::owner_write | fs::perms::others_read);
    Proc q;
    REQUIRE(q.start(exe, {"serve", "--port", "0", "--token-file", t.str("token")}, {"CALIPER_HUB_FILE=" + hub_file}));
    CHECK(q.wait() == 1);
    CHECK(q.text.find("chmod 600") != std::string::npos);
    CHECK_FALSE(fs::exists(hub_file));

    // Without a hub file, the viewers line names the token file.
    fs::permissions(t.str("token"), fs::perms::owner_read | fs::perms::owner_write);
    Proc r;
    REQUIRE(r.start(exe, {"serve", "--port", "0", "--token-file", t.str("token")},
                    {"CALIPER_HUB_FILE=" + t.str("token") + "/hub.json"}));   // no folder has this name
    REQUIRE_MESSAGE(r.read_until("stop with Ctrl-C"), r.text);
    CHECK(r.text.find("/ (the token is in " + t.str("token") + ")\n") != std::string::npos);
    r.stop();
    CHECK(r.wait() == 0);
    CHECK(r.text.find(token) == std::string::npos);
}

TEST_CASE("cli: caliper serve runs as a process without a token file, and its printed link only watches") {
    namespace wire = caliper_net::wire;
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    if (!exe || !*exe) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE is not set: run the ctest entry caliper_cli_serve");
        return;
    }
    TempDir t("serve-own-token");
    Proc p;
    REQUIRE(p.start(exe, {"serve", "--port", "0", "--allow-control"}, {"CALIPER_HUB_FILE=" + t.str("hub.json")}));
    // A failure message never holds the output of this process, which has a token.
    REQUIRE(p.read_until("stop with Ctrl-C"));
    std::ifstream file(t.str("hub.json"));
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    caliper_net::Json hub;
    std::string error;
    REQUIRE(caliper_net::Json::parse(text.data(), text.size(), &hub, &error));
    REQUIRE((hub.find("token") && hub.find("url") && hub.find("stream_url")));
    const std::string full = hub.find("url")->as_string();
    const std::string tag = "viewers   ";
    const size_t at = p.text.find(tag);
    REQUIRE(at != std::string::npos);
    const std::string printed = p.text.substr(at + tag.size(), p.text.find('\n', at) - at - tag.size());
    const std::string address = full.substr(0, full.find('?')) + "?token=";
    REQUIRE(printed.compare(0, address.size(), address) == 0);

    const auto join = [&](HubClient& client, const std::string& link, wire::Hello hello) {
        std::string why;
        REQUIRE(client.c.connect(hub.find("stream_url")->as_string() + link.substr(link.find('?')), &why));
        REQUIRE(client.until([&] { return client.open; }));
        hello.capabilities = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERPRETATION};
        client.send(hello);
    };
    const auto reply = [](HubClient& client, uint32_t id) -> const wire::ControlReply* {
        for (const auto& m : client.got)
            if (auto* r = std::get_if<wire::ControlReply>(&m); r && r->request_id == id) return r;
        return nullptr;
    };
    // Waits until the script has `count` controls, answers the last one with `result` and returns it.
    const auto answer = [](HubClient& client, size_t count, const caliper_net::Json& result) {
        std::vector<wire::Control> controls;
        REQUIRE(client.until([&] {
            controls.clear();
            for (const auto& m : client.got)
                if (auto* c = std::get_if<wire::Control>(&m)) controls.push_back(*c);
            return controls.size() >= count;
        }));
        REQUIRE(controls.size() == count);
        wire::ControlReply done;
        done.request_id = controls.back().request_id;
        done.op = controls.back().op;
        done.status = CALIPER_NET_STATUS_OK;
        done.result = result;
        client.send(done);
        return controls.back();
    };
    wire::Hello script, viewer;
    script.role = CALIPER_NET_ROLE_PRODUCER;
    script.session = wire::Identity{"cli-rights", "train.py", 78, 1}.to_json();
    viewer.role = CALIPER_NET_ROLE_VIEWER;
    HubClient producer, watcher, owner;
    join(producer, full, script);
    REQUIRE(producer.until([&] { return producer.find<wire::Welcome>() != nullptr; }));
    for (auto [client, link] : {std::pair{&watcher, &printed}, std::pair{&owner, &full}}) {
        join(*client, *link, viewer);
        client->send(wire::Attach{"cli-rights"});
        REQUIRE(client->until([c = client] { return c->find<wire::Welcome>() && c->find<wire::Views>(); }));
    }

    // The printed link watches the session. The hub forwards none of its controls.
    REQUIRE(watcher.find<wire::Welcome>()->control == false);
    uint32_t id = 0;
    for (const char* op : {CALIPER_NET_OP_PAUSE, CALIPER_NET_OP_RESUME, CALIPER_NET_OP_STEP, CALIPER_NET_OP_SET, CALIPER_NET_OP_RUN}) {
        CAPTURE(op);
        wire::Control c;
        c.request_id = ++id;
        c.op = op;
        if (c.op == CALIPER_NET_OP_SET || c.op == CALIPER_NET_OP_RUN) c.name = "lr";
        if (c.op == CALIPER_NET_OP_SET) c.value = caliper_net::Json(0.5);
        watcher.send(c);
        REQUIRE(watcher.until([&] { return reply(watcher, id) != nullptr; }));
        CHECK(reply(watcher, id)->status == CALIPER_NET_STATUS_ERROR);
        CHECK(reply(watcher, id)->error.find("code")->as_string() == CALIPER_NET_ERR_FORBIDDEN);
    }
    // The interpretation requests stay allowed, as on a hub without --allow-control. The script gets these four only.
    size_t received = 0;
    for (const std::string request : {R"({"version":1,"method":"feature.show","params":{"layer":0,"feature":2}})",
                                      R"({"version":1,"method":"trace.read","params":{}})",
                                      R"({"version":1,"method":"trace.status","params":{}})",
                                      R"({"version":1,"method":"run.eval","params":{"shape":[1],"data_b64":["AACAPw=="]}})"}) {
        CAPTURE(request);
        wire::Control c;
        c.request_id = ++id;
        c.op = CALIPER_NET_OP_INTERPRET;
        REQUIRE(caliper_net::Json::parse(request.data(), request.size(), &c.interpretation, &error));
        watcher.send(c);
        // The hub answers this pause itself, thus a refusal of the request arrives before that answer.
        wire::Control pause;
        pause.request_id = ++id;
        pause.op = CALIPER_NET_OP_PAUSE;
        watcher.send(pause);
        REQUIRE(watcher.until([&] { return reply(watcher, id) != nullptr; }));
        REQUIRE(reply(watcher, c.request_id) == nullptr);
        caliper_net::Json result = caliper_net::Json::object();
        result.set("seen", 1);
        CHECK(answer(producer, ++received, result).interpretation.dump() == c.interpretation.dump());
        REQUIRE(watcher.until([&] { return reply(watcher, c.request_id) != nullptr; }));
        CHECK(reply(watcher, c.request_id)->status == CALIPER_NET_STATUS_OK);
    }
    // It opens no session either.
    HubClient refused;
    join(refused, printed, script);
    REQUIRE(refused.until([&] { return refused.closed; }));
    REQUIRE(refused.find<wire::Error>());
    CHECK(refused.find<wire::Error>()->code == CALIPER_NET_ERR_UNSUPPORTED);
    CHECK(refused.code == CALIPER_NET_CLOSE_ROLE_REFUSED);

    // The token of the hub file controls the script.
    REQUIRE(owner.find<wire::Welcome>()->control == true);
    wire::Control step;
    step.request_id = 1;
    step.op = CALIPER_NET_OP_STEP;
    step.count = 3;
    owner.send(step);
    CHECK(answer(producer, ++received, {}).count == 3u);
    REQUIRE(owner.until([&] { return reply(owner, 1) != nullptr; }));
    CHECK(reply(owner, 1)->status == CALIPER_NET_STATUS_OK);

    p.stop();
    CHECK(p.wait() == 0);
    const std::string token = printed.substr(address.size());
    CHECK(p.text.find(token, p.text.find(token) + 1) == std::string::npos);   // one time, in the viewer link
    CHECK(p.text.find(hub.find("token")->as_string()) == std::string::npos);
}
