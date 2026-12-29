// Input on the frame thread while the server holds the upgrade request.
// Each case owns a hidden app and its loopback listener. The test thread
// releases the request only after a draw or an end of the attachment.
#include "../support/api_start.h"
#include "../support/app_renderer.h"
#include "../support/net_hub.h"
#include "../support/platform/test_proc_posix.h"
#include "../support/test_temp.h"
#include "compute/live/live_shm.h"

#include <nlohmann/json.hpp>

#include <fstream>

#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

namespace {

// One round of the server of a case. It ends the case when the app or its scripted input ends, because then no event
// comes from it.
std::vector<caliper_net::Event> serve(caliper_net::Server& server, Proc& app) {
    app.read_some(0);
    REQUIRE_FALSE(app.exited());
    REQUIRE_MESSAGE(app.text.find("[ui] stopped:") == std::string::npos, "a step of the scripted input failed");
    return server.poll(20);
}

struct SilentStream {
    const std::filesystem::path dir = caliper_test::unique_temp_path("stream-attach");
    caliper_net::Server server;
    Proc app;
    caliper_net::ConnId connection = 0;

    ~SilentStream() {
        if (app.stop()) app.wait();
        std::filesystem::remove_all(dir);
    }

    // `previous` is the link of an attached stream, and `instrument` an instrument that the app opens before the answer.
    // `earlier` are the steps on the session list before the attach.
    bool start(const std::string& previous = {}, const std::string& instrument = {}, const std::string& earlier = {}) {
        const auto* exe = caliper_test::app_executable();
        if (!exe) return false;
        std::string error;
        REQUIRE_MESSAGE(server.listen(0, &error), error);
        const auto link = "http://127.0.0.1:" + std::to_string(server.port()) + "/?token=" + hub_test::kToken;
        std::filesystem::create_directories(dir / "data");
        std::filesystem::create_directories(dir / "user");
        // The page step reads a complete draw after the server received the request.
        // Thus a draw during startup cannot count as progress during the attach.
        const auto accepted = dir / "accepted";
        std::string script = "patience event;";
        if (!previous.empty())
            script += "page live;press page:home;page landing;setup dismiss;press button:attach-session;" + earlier + "press session:link;type " + link +
                      ";press session:attach-link;";
        script += "wait-file " + accepted.string();
        // The last step reads a complete draw after the attach.
        script += instrument.empty() ? ";page landing"
            : ";page instrument;touch " + (dir / "opened").string() + ";wait-file " + (dir / "attached").string() +
              ";touch " + (dir / "drawn").string();
        if (!previous.empty() && earlier.empty()) script += ";press session:cancel;press command:live;page live";
        std::vector<std::string> args = {"--hidden", "--url", "-", "--workspace", (dir / "ws").string()};
        std::vector<std::string> env = {
            std::string(caliper_env::kDataDir) + "=" + (dir / "data").string(),
            std::string(caliper_env::kUserInstrumentsDir) + "=" + (dir / "user").string(),
            std::string(caliper_env::kTestBlueprintUi) + "=" + script};
        if (!instrument.empty()) {
            const char* folder = std::getenv(caliper_env::kTestInstruments);
            REQUIRE(folder);
            args.insert(args.end(), {"--instruments", folder});
            env.push_back(std::string(caliper_env::kAutolaunch) + "=" + instrument);
            env.push_back(std::string(caliper_env::kFrameLog) + "=" + (dir / "frames.tsv").string());
        }
        REQUIRE(app.start(exe, caliper_test::with_api(dir, args), env, (previous.empty() ? link : previous) + "\n"));
        if (!app.read_until("[live] attaching to ")) {
            CHECK_FALSE(caliper_test::app_renderer_ready(app.text, app.wait()));
            return false;
        }
        for (;;) {
            for (const auto& event : serve(server, app)) {
                REQUIRE(event.type == caliper_net::Event::Type::Request);
                REQUIRE(event.request.websocket);
                connection = event.conn;
                server.watch_end(connection);
                REQUIRE(std::ofstream(accepted).good());
                return true;
            }
        }
    }

    template<class T>
    void send(const T& message) {
        caliper_net::Bytes bytes;
        REQUIRE(hub_test::wire::encode(message, &bytes));
        REQUIRE(server.send(connection, bytes.data(), bytes.size()));
    }

    // Answers the held request as a server with one session, and serves the connection until the app attached.
    void attach() {
        REQUIRE(server.accept(connection));
        const auto before = app.text.size();
        const auto round = [&] {   // it sends the waiting messages and tells if one arrived
            bool message = false;
            for (const auto& event : serve(server, app)) {
                REQUIRE(event.type != caliper_net::Event::Type::Closed);
                message |= event.type == caliper_net::Event::Type::Message;
            }
            return message;
        };
        while (!round()) {}
        hub_test::wire::Welcome welcome;
        welcome.role = CALIPER_NET_ROLE_HUB;
        send(welcome);
        hub_test::wire::Views views;
        views.session = "train";
        send(views);
        while (app.text.find("[live] attached:", before) == std::string::npos) round();
    }

    void wait_closed() {
        for (;;) {
            for (const auto& event : serve(server, app))
                if (event.type == caliper_net::Event::Type::Closed && event.conn == connection) return;
        }
    }
};

// A session in the list of the app whose script accepts a viewer and does not answer it.
struct SilentScript {
    std::filesystem::path folder = "/tmp/caliper-script-XXXXXX";   // a socket address has about 100 characters
    caliper_live::SessionPaths paths;
    caliper_live::ProcessFd token, listener;

    explicit SilentScript(const std::filesystem::path& data) {
        const auto sessions = caliper_live::sessions_dir(data.string());
        std::filesystem::create_directories(sessions);
        paths = caliper_live::session_paths(sessions, "late");
        std::string why;
        REQUIRE_MESSAGE(caliper_live::claim_token(paths, "late", token, &why), why);
        std::string name = folder.string();
        REQUIRE(::mkdtemp(name.data()));
        folder = name;
        sockaddr_un at{};
        at.sun_family = AF_UNIX;
        const auto target = (folder / "s").string();
        std::copy(target.begin(), target.end(), at.sun_path);
        listener.open([] { return ::socket(AF_UNIX, SOCK_STREAM, 0); });
        REQUIRE(::fcntl(listener.get(), F_SETFD, FD_CLOEXEC) == 0);   // the app must not hold it open
        REQUIRE(::bind(listener.get(), reinterpret_cast<const sockaddr*>(&at), sizeof at) == 0);
        REQUIRE(::listen(listener.get(), 1) == 0);
        std::filesystem::create_symlink(target, paths.socket);
        caliper_live::SessionFile record;
        record.protocol = CALIPER_LIVE_PROTOCOL_VERSION;
        record.pid = ::getpid();
        record.proc_start_us = caliper_live::proc_start_us(record.pid);
        record.session = "late";
        record.script = "late.py";
        REQUIRE_MESSAGE(caliper_live::write_session_file(paths.record, record, &why), why);
    }
    ~SilentScript() { std::filesystem::remove_all(folder); }

    // The end of the script refuses the viewer that waits.
    void end() { listener.close(); }
};

// A run that the app started, whose server answers the runner and then stays silent. The script ends when the test
// writes to its pipe.
struct SilentRun {
    const std::filesystem::path dir = caliper_test::unique_temp_path("stream-run");
    caliper_net::Server server;
    Proc app;
    caliper_net::ConnId runner = 0, window = 0;
    bool stop_asked = false;

    ~SilentRun() {
        if (app.stop()) app.wait();
        std::filesystem::remove_all(dir);
    }

    std::string address() const { return "ws://127.0.0.1:" + std::to_string(server.port()) + CALIPER_NET_PATH; }

    bool start() {
        const auto* exe = caliper_test::app_executable();
        if (!exe) return false;
        std::string error;
        REQUIRE_MESSAGE(server.listen(0, &error), error);
        for (const char* folder : {"data", "user", "ws"}) std::filesystem::create_directories(dir / folder);
        REQUIRE(std::ofstream(dir / "ws/train.py").good());
        REQUIRE(::mkfifo((dir / "end").c_str(), 0600) == 0);
        // The runner starts it with the script, which this one does not read. The app also starts it, without a file for
        // the link, to read which modules it has. Only the run waits for the pipe.
        const auto python = dir / "python";
        std::ofstream(python) << "#!/bin/sh\nlink=$" << caliper_env::kRunLinkFile << "\n[ \"$link\" ] || exit 1\necho '" << address() << "?token="
                              << hub_test::kToken << "' > \"$link.new\"\nmv \"$link.new\" \"$link\"\nread end < '"
                              << (dir / "end").string() << "'\n";
        std::filesystem::permissions(python, std::filesystem::perms::owner_all);
        REQUIRE((std::ofstream(dir / "decisions") << "approve run.start api\napprove run.stop api\n").good());
        REQUIRE(app.start(exe, caliper_test::with_api(dir, {"--hidden", "--workspace", (dir / "ws").string()}),
            {std::string(caliper_env::kDataDir) + "=" + (dir / "data").string(),
             std::string(caliper_env::kUserInstrumentsDir) + "=" + (dir / "user").string(),
             std::string(caliper_env::kRunPython) + "=" + python.string(),
             std::string(caliper_env::kTestApprovals) + "=" + (dir / "decisions").string(),
             std::string(caliper_env::kTestBlueprintUi) + "=patience event;page landing"}));
        if (!app.read_until("[api] Instruments in a browser")) {
            CHECK_FALSE(caliper_test::app_renderer_ready(app.text, app.wait()));
            return false;
        }
        command("run.start", {{"script", "train.py"}});
        while (!window) poll();
        return true;
    }

    // The first connection is the one of the runner. The second one is the attach of the window, which gets no answer.
    void poll() {
        for (const auto& event : serve(server, app)) {
            if (event.type == caliper_net::Event::Type::Request) {
                if (!runner) REQUIRE(server.accept(runner = event.conn));
                else server.watch_end(window = event.conn);
            } else if (event.type == caliper_net::Event::Type::Message) {
                hub_test::wire::Message message;
                REQUIRE(hub_test::wire::decode(event.data.data(), event.data.size(), &message).ok());
                stop_asked |= std::holds_alternative<hub_test::wire::Control>(message);
            } else if (event.type == caliper_net::Event::Type::Closed) {
                (event.conn == window ? window : runner) = 0;
            }
        }
    }

    void end_script() { REQUIRE((std::ofstream(dir / "end") << "end\n").good()); }

    nlohmann::json command(const std::string& name, const nlohmann::json& args) {
        const auto api = nlohmann::json::parse(std::ifstream(dir / "data/api.json"));
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(api.at("port").get<uint16_t>());
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        REQUIRE(::connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0);
        const auto body = args.dump();
        const auto request = "POST /v0/commands/" + name + " HTTP/1.1\r\nHost: 127.0.0.1:" +
            std::to_string(ntohs(to.sin_port)) + "\r\nAuthorization: Bearer " + caliper_test::api_token(dir) +
            "\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\n\r\n" + body;
        REQUIRE(::send(fd, request.data(), request.size(), 0) == static_cast<ssize_t>(request.size()));
        std::string answer;
        char part[4096];
        for (ssize_t n; (n = ::recv(fd, part, sizeof part, 0)) > 0;) answer.append(part, static_cast<size_t>(n));
        ::close(fd);
        const auto start = answer.find("\r\n\r\n");
        REQUIRE(start != std::string::npos);
        return nlohmann::json::parse(answer.substr(start + 4));
    }

    nlohmann::json run() { return command("run.list", nlohmann::json::object()).at("result").at("runs").at(0); }
};

}  // namespace

TEST_CASE("stream attach: the app draws the same page while the server is silent") {
    SilentStream stream;
    if (!stream.start()) return;
    auto& app = stream.app;
    // Stop at the first confirmed draw or the end of the attach, whichever comes first.
    const std::string draw = "[ui] page landing";
    auto end = [&] {
        return std::min(app.text.find("[live] attached:"), app.text.find("[live] attach failed:"));
    };
    while (app.text.find(draw) == std::string::npos && end() == std::string::npos && !app.eof)
        app.read_some(-1);
    size_t frames = 0;
    for (auto at = app.text.find(draw); at < end(); at = app.text.find(draw, at + draw.size())) ++frames;
    MESSAGE("Confirmed frames during attach = " << frames);
    CHECK(frames > 0);
    stream.server.close(stream.connection);
    REQUIRE(app.stop());
    CHECK(app.wait() == 0);
}

TEST_CASE("stream attach: Cancel closes the pending socket and keeps the earlier attachment") {
    hub_test::HubRunner hub;
    hub_test::World world;
    auto producer = hub_test::producer(world, hub, "previous", 1);
    hub_test::sync(world, *producer);
    SilentStream stream;
    if (!stream.start(hub.url())) return;
    stream.wait_closed();
    auto& app = stream.app;
    REQUIRE(app.read_until("[ui] done"));
    const auto cancel = app.text.find("[ui] pressed session:cancel");
    REQUIRE(cancel != std::string::npos);
    CHECK(app.text.find("[ui] page live", cancel) != std::string::npos);
    CHECK(app.text.find("[live] detached:") == std::string::npos);
    CHECK(app.text.find("[live] attach failed:") == std::string::npos);
    REQUIRE(app.stop());
    CHECK(app.wait() == 0);
}

TEST_CASE("stream attach: a script that refuses an earlier attach does not cancel the stream that the person asked for next") {
    hub_test::HubRunner hub;
    hub_test::World world;
    auto producer = hub_test::producer(world, hub, "previous", 1);
    hub_test::sync(world, *producer);
    SilentStream stream;
    SilentScript script(stream.dir / "data");
    if (!stream.start(hub.url(), {}, "press session:attach;page live;press page:home;page landing;"))
        return;
    script.end();
    auto& app = stream.app;
    REQUIRE(app.read_until("[live] attach failed: late.py"));
    stream.attach();
    const auto refused = app.text.find("[live] attach failed: late.py");
    CHECK(app.text.find("its script has ended", refused) != std::string::npos);
    CHECK(app.text.find("[live] attached: fake_train.py", refused) == std::string::npos);   // the earlier stream
    REQUIRE(app.stop());
    CHECK(app.wait() == 0);
}

TEST_CASE("stream attach: the server refusal reaches the app with its original reason") {
    SilentStream stream;
    if (!stream.start()) return;
    REQUIRE(stream.server.reject(stream.connection, 400));
    stream.wait_closed();
    auto& app = stream.app;
    REQUIRE(app.read_until("[live] attach failed:"));
    REQUIRE(app.stop());
    CHECK(app.wait() == 0);
    const auto address = "ws://127.0.0.1:" + std::to_string(stream.server.port()) + CALIPER_NET_PATH;
    CHECK(app.text.find("[live] attach failed: " + address +
                        ": the server refused the upgrade (HTTP 400) at " + address) != std::string::npos);
}

TEST_CASE("stream attach: a C++ instrument that is open when the server answers keeps the page") {
    SilentStream stream;
    if (!stream.start({}, "ai.caliperapp.hello-world")) return;
    auto& app = stream.app;
    REQUIRE(app.read_until("[ui] touch opened"));
    stream.attach();
    REQUIRE(std::ofstream(stream.dir / "attached").good());
    CHECK(app.read_until("[ui] done"));
    REQUIRE(app.stop());
    CHECK(app.wait() == 0);
    size_t instrument = 0, live = 0;
    std::string row;
    for (std::ifstream frames(stream.dir / "frames.tsv"); std::getline(frames, row);) {
        instrument += row.find("\tinstrument\t") != std::string::npos;
        live += row.find("\tlive\t") != std::string::npos;
    }
    CHECK(instrument > 0);
    CHECK(live == 0);
}

TEST_CASE("stream attach: the attach to a run ends with the reason when its script ends") {
    SilentRun run;
    if (!run.start()) return;
    run.end_script();
    while (run.window) run.poll();
    REQUIRE(run.app.stop());
    CHECK(run.app.wait() == 0);
    CHECK(run.app.text.find("[live] attach failed: " + run.address() + ": the process of the script has ended") !=
          std::string::npos);
}

TEST_CASE("stream attach: Stop of a run ends its attach without a failure, also when the connection fails first") {
    SilentRun run;
    if (!run.start()) return;
    run.command("run.stop", {{"run", run.run().at("id")}, {"kill_after_s", 600}});
    while (!run.stop_asked) {
        REQUIRE(run.runner);
        run.poll();
    }
    REQUIRE(run.server.reject(run.window, 503));
    while (run.window) run.poll();
    run.end_script();
    while (run.run().at("state") != "exited") run.poll();
    REQUIRE(run.app.stop());
    CHECK(run.app.wait() == 0);
    CHECK(run.app.text.find("[live] attach failed:") == std::string::npos);
}

TEST_CASE("stream attach: refusal after an empty session list restores the previous stream once") {
    hub_test::HubRunner hub;
    hub_test::World world;
    auto producer = hub_test::producer(world, hub, "previous", 1);
    hub_test::sync(world, *producer);
    SilentStream stream;
    if (!stream.start(hub.url(), {}, "worker idle;")) return;
    auto& app = stream.app;
    REQUIRE(app.read_until("[ui] done"));
    REQUIRE(stream.server.accept(stream.connection));
    namespace wire = hub_test::wire;
    auto receive = [&]() -> wire::Message {
        for (;;) {
            for (const auto& event : stream.server.poll(-1)) {
                REQUIRE(event.type != caliper_net::Event::Type::Closed);
                if (event.type != caliper_net::Event::Type::Message) continue;
                wire::Message message;
                REQUIRE(wire::decode(event.data.data(), event.data.size(), &message).ok());
                return message;
            }
        }
    };
    REQUIRE(std::holds_alternative<wire::Hello>(receive()));
    wire::Welcome welcome;
    welcome.role = CALIPER_NET_ROLE_HUB;
    stream.send(welcome);
    stream.send(wire::Sessions{});
    // The receiver holds the first answer until the window takes it. A
    // reply to the next message proves the pending handoff finished.
    stream.send(wire::Ping{1});
    REQUIRE(std::holds_alternative<wire::Pong>(receive()));
    stream.server.close(stream.connection, CALIPER_NET_CLOSE_ROLE_REFUSED);
    stream.wait_closed();

    const std::string failure = "[live] attach failed:";
    while (!app.eof && app.text.find(failure) == std::string::npos &&
           app.text.find("[live] session ended:") == std::string::npos)
        app.read_some(-1);
    const auto refused = app.text.find(failure);
    REQUIRE(refused != std::string::npos);
    CHECK(app.text.find("the server does not take viewers", refused) != std::string::npos);
    const std::string original = "[live] attached: fake_train.py (pid 1)";
    while (!app.eof && app.text.find(original, refused) == std::string::npos) app.read_some(-1);
    REQUIRE(app.text.find(original, refused) != std::string::npos);
    hub_test::sync(world, *producer);
    REQUIRE(app.stop());
    CHECK(app.wait() == 0);
    CHECK(app.text.find(failure, refused + 1) == std::string::npos);
    CHECK(app.text.find("[live] session ended:") == std::string::npos);
    const auto first = app.text.find(original);
    REQUIRE(first < refused);
    CHECK(app.text.find("[live] attached:", first + 1) == app.text.find(original, refused));
    CHECK(app.text.find("[live] attached:", app.text.find(original, refused) + 1) == std::string::npos);
    CHECK(app.text.find(hub_test::kToken) == std::string::npos);
}
