#include "../app_fixture.h"
#include "../../support/platform/test_proc_posix.h"
TEST_CASE("app session: the hidden app runs a command script on its workspace and closes it on SIGTERM") {
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    const char* instruments = std::getenv("CALIPER_TEST_INSTRUMENTS");
    REQUIRE_MESSAGE((exe && *exe), "caliper_app_session_hidden supplies the application");
    REQUIRE_MESSAGE((instruments && *instruments), "caliper_app_session_hidden supplies the instruments");
    TempDir t("app");
    const std::string ws = t.str("ws");
    const std::string data = t.str("data");
    const std::string csv = t.str("inputs/temps.csv");
    std::string rows = "step,temp,pressure\n";
    for (int i = 0; i < 50; ++i)
        rows += std::to_string(i) + "," + std::to_string(20.0 + 0.1 * i) + "," + std::to_string(1.0 + 0.01 * i) + "\n";
    write_text(csv, rows);
    const std::vector<json> script = {
        {{"name", "data.import"}, {"args", {{"paths", {csv}}, {"run", false}}}},
        {{"name", "loader.run"}, {"args", {{"id", "temps"}}}},
        {{"name", "blueprint.new"}, {"args", {{"title", "Temperatures"}}}},
        {{"name", "source.add"}, {"args", {{"id", "t"}, {"catalog", "table:temps"}}}},
        {{"name", "panel.create"},
         {"args", {{"id", "curve"}, {"primitive", "series"}, {"title", "Temperature"},
                   {"bind", {{"x", "t.step"}, {"y", {"t.temp"}}}}}}},
        {{"name", "panel.create"},
         {"args", {{"id", "rows"}, {"primitive", "table"}, {"bind", {{"rows", "t"}}},
                   {"options", {{"columns", {"step", "temp"}}}}}}},
        {{"name", "instrument.save"}, {"args", {{"id", "temps-board"}}}},
        {{"name", "app.info"}},
        {{"name", "app.instruments"}},
        {{"name", "app.launch"}, {"args", {{"id", "ai.caliperapp.hello-world"}}}},
        {{"name", "capture.frame"}},
        {{"name", "panel.render"}, {"args", {{"id", "curve"}}}},
    };
    std::string text;
    for (const json& j : script) text += j.dump() + "\n";
    write_text(t.str("script.jsonl"), text);
    fs::create_directories(t.str("user-instruments"));

    Proc p;
    REQUIRE(p.start(exe, {"--hidden", "--instruments", instruments, "--workspace", ws, "--api", "--api-port", "0"},
                    {"CALIPER_DATA_DIR=" + data, "CALIPER_USER_INSTRUMENTS_DIR=" + t.str("user-instruments"),
                     "CALIPER_WINDOW_SIZE=640x400", "CALIPER_COMMAND_SCRIPT=" + t.str("script.jsonl"),
                     "CALIPER_COMMAND_RESULTS=" + t.str("results.jsonl")}));
    REQUIRE_MESSAGE(p.read_until("[session] script done:"), p.text);
    const bool metal = p.text.find("[renderer] metal") != std::string::npos;

    std::vector<json> results;
    std::istringstream in(read_text(t.str("results.jsonl")));
    for (std::string line; std::getline(in, line);) results.push_back(json::parse(line));
    REQUIRE(results.size() == script.size() + 1);
    for (size_t i = 0; i + 4 < script.size(); ++i) {
        CAPTURE(results[i].dump());
        CHECK(results[i]["ok"] == true);
    }
    CHECK(results[1]["result"]["outputs"][0]["rows"] == 50);
    CHECK(results[6]["result"]["manifest"] == "instruments/temps-board/temps-board.caliper.toml");
    CHECK(results[7]["result"]["services"].size() > 0);
    CHECK(results[8]["ok"] == true);
    // app.launch opens the fixture's page, as POST /v0/instruments/{id}/launch does.
    // A library host reports PENDING until its first complete frame arrives.
    REQUIRE_MESSAGE(results[9]["ok"] == true, results[9].dump());
    CHECK(results[9]["result"]["id"] == "ai.caliperapp.hello-world");
    CHECK((results[9]["result"]["status"] == "ACTIVE" || results[9]["result"]["status"] == "PENDING"));
    if (metal) {
        REQUIRE_MESSAGE(results[10]["ok"] == true, results[10].dump());
        const std::string png = unb64(results[10]["result"]["png_base64"].get<std::string>());
        int w = 0, h = 0, n = 0;
        unsigned char* px = stbi_load_from_memory((const unsigned char*)png.data(), (int)png.size(), &w, &h, &n, 4);
        REQUIRE(px != nullptr);
        stbi_image_free(px);
        CHECK(((w == 640 && h == 400) || (w == 1280 && h == 800)));
        CHECK(results[10]["result"]["width"] == w);
    } else {
        CHECK(results[10]["error"]["code"] == "capture.unavailable");
    }
    // panel.render draws the panel with the blueprint runtime on a canvas that
    // shares the app's font atlas.
    if (metal) {
        REQUIRE_MESSAGE(results[11]["ok"] == true, results[11].dump());
        CHECK(results[11]["result"]["width"] == 800);
        CHECK(results[11]["result"]["height"] == 500);
    } else {
        CHECK(results[11]["error"]["code"] == "panel.render_failed");
    }
    CHECK(results.back() == json{{"done", true}, {"commands", (int)script.size()}, {"failed", metal ? 0 : 2}});

    const json api = json::parse(read_text(t.str("data") + "/api.json"));
    const int port = api["port"].get<int>();
    const std::string token = api["token"].get<std::string>();
    json instrument_rows = json::array();
    bool active = false;
    do {
        cb::mcp::HttpRequest request;
        request.method = "POST";
        request.target = "/v0/commands/app.instruments";
        request.body = "{}";
        request.headers = {{"Authorization", "Bearer " + token}, {"Content-Type", "application/json"}};
        cb::mcp::HttpLimits limits;
        const auto response = cb::mcp::loopback_http_request("127.0.0.1", port, request, limits);
        REQUIRE_MESSAGE(response.ok(), response.error.message);
        REQUIRE(response.status == 200);
        const json reply = json::parse(response.body);
        REQUIRE(reply["ok"] == true);
        instrument_rows = reply["result"]["instruments"];
        std::string status = "absent";
        for (const auto& entry : instrument_rows)
            if (entry["id"] == "ai.caliperapp.hello-world") status = entry["status"].get<std::string>();
        active = status == "ACTIVE";
        if (!active) {
            CAPTURE(instrument_rows.dump());
            // The script launched the instrument, so only PENDING can still become ACTIVE.
            REQUIRE_MESSAGE(status == "PENDING", "ai.caliperapp.hello-world is " << status);
            // The app is gone, so the status cannot change any more.
            REQUIRE_MESSAGE(!(p.eof || p.exited()), p.text);
            p.read_some(20);
        }
    } while (!active);

    // SIGTERM closes the hidden window as a click would; the session closes
    // its journal and its database before the process ends.
    REQUIRE(p.stop());   // the app still runs when the test stops it
    CHECK_MESSAGE(p.wait() == 0, p.text);
    CHECK(p.text.find("[session] workspace " + ws + " (--workspace) opened in ") != std::string::npos);
    CHECK(p.text.find("[session] command loader.run (ui)") != std::string::npos);
    CHECK(p.text.find("[session] command instrument.save (ui)") != std::string::npos);
    CHECK(p.text.find("[session] workspace " + ws + " closed") != std::string::npos);

    CHECK(fs::is_regular_file(ws + "/instruments/temps-board/temps-board.blueprint.toml"));
    CHECK(fs::is_regular_file(ws + "/instruments/temps-board/temps-board.caliper.toml"));
    CHECK(fs::is_regular_file(ws + "/loaders/temps.loader.toml"));
    CHECK(fs::is_regular_file(ws + "/workspace.duckdb"));
    CHECK_FALSE(fs::exists(data + "/workspace"));   // the chosen workspace, not the default one
    const auto read = cb::read_journal(ws + "/journal/commands.jsonl");
    REQUIRE(read.error.ok());
    std::vector<std::string> names;
    for (const auto& e : read.events) {
        CHECK(e.origin == cb::CommandOrigin::ui);
        CHECK(e.ok);
        names.push_back(e.name);
    }
    CHECK(names == std::vector<std::string>{"data.import", "loader.run", "blueprint.new", "source.add", "panel.create",
                                            "panel.create", "instrument.save"});
    // The workspace the app left opens here to the same blueprint.
    const cb::BlueprintReplay replay = cb::replay_blueprint_journal(caliper_ui::luau_checks(), ws);
    REQUIRE(replay.blueprint.has_value());
    CHECK(replay.blueprint->panels.size() == 2);
    auto again = cb::Session::open(caliper_ui::luau_checks(), ws);
    REQUIRE_MESSAGE(again.session != nullptr, again.error.message);
    const cb::CommandResult listed = again.session->follow_job(again.session->invoke(inv("instrument.list")));
    REQUIRE(listed.ok);
    CHECK(listed.result["instruments"][0]["id"] == "temps-board");
}
