// test_cpp_sending.cpp: comprehensive tests for Caliper::Caliper sending
// (framework isolation, local shm, serve, Hub connect, data views, 3.2 scenes,
// run controls, selection, refusal, and controller reconnection).
#define DOCTEST_CONFIG_IMPLEMENT
#include "../../../tests/support/test_notice.h"
#include "sending_support.h"
#include "../../../tests/support/scoped_env.h"

TEST_CASE("regression: ParamHandle, ActionHandle, ItemSpace, and Scene remain safe after remove and Session destruction") {
    caliper::ParamHandle<double> removed_param;
    caliper::ParamHandle<double> replaced_param;
    caliper::ParamHandle<int64_t> live_param;
    caliper::ActionHandle removed_act;
    caliper::ActionHandle live_act;
    caliper::ItemSpace space;
    caliper::Scene scene_handle;

    {
        caliper::Session sess;
        removed_param = sess.param("lr", 0.01);
        CHECK_FALSE(removed_param.removed());
        CHECK(removed_param.value() == doctest::Approx(0.01));
        CHECK(removed_param.remove());
        CHECK(removed_param.removed());
        CHECK_FALSE(removed_param.remove());

        replaced_param = sess.param("alpha", 1.0);
        auto newer_param = sess.param("alpha", 2.0);
        CHECK(replaced_param.removed());
        CHECK_FALSE(newer_param.removed());

        live_param = sess.param("epochs", int64_t(10));

        removed_act = sess.action("reset", []() { return std::string("reset"); });
        CHECK(removed_act.remove());
        CHECK(removed_act.removed());
        live_act = sess.action("ping", []() { return std::string("pong"); });

        space = sess.items("samples");
        space.select({3, 1});
        CHECK(space.selection() == std::vector<int64_t>{1, 3});

        scene_handle = sess.scene("world", true);
        CHECK(scene_handle.is_3d());

        // Validation guards: INT64_MIN, invalid UTF-8, malformed view_camera_json, scene bounds.
        CHECK_THROWS_AS(sess.param("bad_i64", INT64_MIN), std::invalid_argument);
        CHECK_THROWS_AS(sess.param("bad_utf8", std::string("\xFF\xFE")), std::invalid_argument);
        caliper::SceneOptions bad_scene;
        bad_scene.view_camera_json = "{not valid json";
        CHECK_THROWS_AS(sess.scene("bad_cam_scene", bad_scene), std::invalid_argument);

        std::vector<float> orig = {0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
        std::vector<float> vecs = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        std::vector<float> short_vals = {1.0f};
        caliper::SceneArrowsOptions bad_arrows;
        bad_arrows.values = caliper::TensorView::from_vector(short_vals, {1});
        CHECK_THROWS_AS(scene_handle.arrows("bad_a", caliper::TensorView::from_vector(orig, {2, 3}),
                                            caliper::TensorView::from_vector(vecs, {2, 3}), bad_arrows),
                        std::invalid_argument);
        std::vector<uint8_t> bad_img(30, 0);
        CHECK_THROWS_AS(scene_handle.image("bad_i", caliper::TensorView::from_vector(bad_img, {5, 6, 1})),
                        std::invalid_argument);
    }

    // Session is destroyed: every handle must degrade safely with zero UAF.
    CHECK(removed_param.removed());
    CHECK(removed_param.value() == doctest::Approx(0.0));
    CHECK_FALSE(removed_param.pending().has_value());
    CHECK(removed_param.version() == 0);
    CHECK_FALSE(removed_param.remove());
    CHECK_THROWS_AS(removed_param.set(0.5), std::runtime_error);

    CHECK(replaced_param.removed());
    CHECK(replaced_param.value() == doctest::Approx(0.0));
    CHECK(live_param.removed());
    CHECK(live_param.value() == 0);
    CHECK_THROWS_AS(live_param.set(int64_t(5)), std::runtime_error);

    CHECK(removed_act.removed());
    CHECK_FALSE(removed_act.remove());
    CHECK(live_act.removed());
    CHECK_FALSE(live_act.remove());

    CHECK(space.selection().empty());
    CHECK_FALSE(space.truncated());
    CHECK(space.select({1, 2}).empty());
    space.clear();

    CHECK_FALSE(scene_handle.is_3d());
    CHECK_FALSE(scene_handle.watched());
    CHECK_FALSE(scene_handle.clear());
}

TEST_CASE("Concurrent first show calls share the view epoch and obey the rate limit") {
    caliper::Session sess;
    caliper::ShowOptions opts;
    opts.rate_hz = 0;
    auto first_opts = opts;
    const std::array<float, 4> values{1, 2, 3, 4};
    const auto host = caliper::TensorView::from_cpu(values.data(), caliper::DType::F32, {2, 2});

    bool remove = false;
    bool declare_first = true;
    bool throttled = false;
    SUBCASE("Both calls publish at an unlimited rate") {}
    SUBCASE("The later publication inherits the first publication's rate limit") {
        opts.rate_hz.reset();
        // The interval of the smallest normal rate is not finite, thus a stalled host cannot reach the next publication.
        first_opts.rate_hz = std::numeric_limits<double>::min();
        throttled = true;
    }
    SUBCASE("The default rate allows the next publication at the interval boundary") {
        caliper::detail::ViewRecord view;
        // The sender measures the default interval in whole nanoseconds.
        const auto interval = static_cast<uint64_t>(1'000'000'000 / caliper::kDefaultRateHz);
        view.last_emit_ns = interval;
        CHECK_FALSE(rate_limited(view, std::nullopt, view.last_emit_ns, {}));
        view.seq = 1;
        CHECK(rate_limited(view, std::nullopt, view.last_emit_ns + interval - 1, {}));
        CHECK_FALSE(rate_limited(view, std::nullopt, view.last_emit_ns + interval, {}));
        return;
    }
    SUBCASE("A step that ends in a hold takes one snapshot at any rate") {
        caliper::detail::ViewRecord view;
        view.rate_hz = std::numeric_limits<double>::min();
        view.seq = 1;
        view.last_emit_step = 3;
        CHECK(rate_limited(view, std::nullopt, 1, {4, false}));
        CHECK_FALSE(rate_limited(view, std::nullopt, 1, {4, true}));
        CHECK(rate_limited(view, std::nullopt, 1, {3, true}));
        return;
    }
    SUBCASE("Remove cancels a call before declaration") {
        remove = true;
        declare_first = false;
    }
    SUBCASE("Remove cancels a call from before a new declaration") { remove = true; }

    std::promise<void> entered, resume;
    auto reached = entered.get_future();
    auto released = resume.get_future();
    bool copying = false;  // set on the show thread before `entered`, read after `reached`
    auto slow = host;
    slow.device = caliper::Device::cuda();
    slow.to_cpu = [&] {
        copying = true;
        entered.set_value();
        released.wait();
        return host;
    };
    auto shown = std::async(std::launch::async, [&] {
        // Ends the test's wait for the copy also when show() returns or throws before it.
        struct Leave {
            std::promise<void>& entered;
            const bool& copying;
            ~Leave() {
                if (!copying) entered.set_value();
            }
        } leave{entered, copying};
        return sess.show(slow, "grid", opts);
    });
    // Releases the held call also when an assertion ends the test early, before `shown` joins it.
    struct Release {
        std::promise<void>& resume;
        bool sent = false;
        void operator()() {
            if (!sent) resume.set_value();
            sent = true;
        }
        ~Release() { (*this)(); }
    } release{resume};
    reached.wait();
    REQUIRE(copying);

    if (declare_first) CHECK(sess.show(host, "grid", first_opts));
    if (remove) {
        sess.remove("grid");
        if (declare_first) CHECK(sess.show(host, "grid", first_opts));
    }
    release();
    CHECK(shown.get() == (!remove && !throttled));
    CHECK(sess.data_view("grid").empty() == !declare_first);
}


TEST_CASE("serve() writes the control link to CALIPER_RUN_LINK_FILE atomically, and its public names only watch") {
    const fs::path scratch_dir = fs::path(CALIPER_CPP_TEST_SCRATCH_DIR) / "run_link_file_test";
    std::error_code ec;
    fs::remove_all(scratch_dir, ec);
    const fs::path link_file = scratch_dir / "nested" / "link.txt";

    caliper_test::ScopedEnv link("CALIPER_RUN_LINK_FILE", link_file.u8string().c_str());

    caliper::Session sess;
    caliper::ServeOptions sopts;
    sopts.port = 0;
    sopts.script = "managed_link_test";
    sopts.token = "watch-token-of-the-host";
    sopts.control_token = "control-token-of-the-host";
    // connect() starts the sender with random tokens. serve() then listens with the tokens of its options.
    sess.connect("ws://127.0.0.1:1/v3/stream");
    sess.serve(sopts);
    REQUIRE(sess.serving());

    REQUIRE(fs::is_regular_file(link_file));
    check_link_access(link_file);
    std::ifstream in(link_file, std::ios::binary);
    std::string contents((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(contents == "http://127.0.0.1:" + std::to_string(sess.port()) + "/?token=" + sopts.control_token + "\n");
    for (const std::string& name : {sess.url(), sess.stream_url(), sess.token()}) {
        CHECK(name.find(sopts.token) != std::string::npos);
        CHECK(name.find(sopts.control_token) == std::string::npos);
    }

    // Verify no leftover temporary sibling remains.
    int extra_count = 0;
    for (const auto& entry : fs::directory_iterator(link_file.parent_path())) {
        if (entry.path() != link_file) ++extra_count;
    }
    CHECK(extra_count == 0);

    sess.close();
    fs::remove_all(scratch_dir, ec);
}

int main(int argc, char** argv) {
    if (const auto result = run_role(argc, argv)) return *result;
    return doctest::Context(argc, argv).run();
}
