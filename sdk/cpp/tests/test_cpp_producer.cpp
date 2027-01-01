// test_cpp_producer.cpp: lazy dlopen of libcaliper_producer.dylib, zero-copy
// MTLBuffer publish(), WGSL confusion-matrix compute kernel execution,
// PROGRAM_STATE, program.<id> snapshot output, rebind, and removal.
#define DOCTEST_CONFIG_IMPLEMENT
#include "../../../tests/support/gpu_skip.h"

#include <caliper/caliper.hpp>

#include "caliper/live_net.h"
#include "program_runtime.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "protocol/base/sha256.h"
#include "test_metal_buf.h"
#include "test_viewer_helper.h"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace wire = caliper_net::wire;
using caliper_net::Json;

namespace {

const char* kConfusionWgsl = R"wgsl(
@group(0) @binding(0) var<storage, read> logits: array<f32>;
@group(0) @binding(1) var<storage, read> labels: array<u32>;
@group(0) @binding(2) var<storage, read_write> out: array<f32>;

@compute @workgroup_size(1)
fn compute_confusion() {
    for (var k = 0u; k < 100u; k = k + 1u) {
        out[k] = 0.0;
    }
    let n = min(arrayLength(&labels), arrayLength(&logits) / 10u);
    for (var i = 0u; i < n; i = i + 1u) {
        let true_cls = labels[i];
        if (true_cls < 10u) {
            let base = i * 10u;
            var best_c = 0u;
            var best_v = logits[base];
            for (var c = 1u; c < 10u; c = c + 1u) {
                let v = logits[base + c];
                if (v > best_v) {
                    best_v = v;
                    best_c = c;
                }
            }
            let idx = true_cls * 10u + best_c;
            out[idx] = out[idx] + 1.0;
        }
    }
}
)wgsl";

wire::Program make_confusion_program(uint32_t req_id) {
    wire::Program p;
    p.request_id = req_id;
    p.op = CALIPER_NET_PROGRAM_SET;
    p.id = "probe_confusion";
    p.wgsl = std::string(kConfusionWgsl);
    p.sha256 = caliper_host::sha256_hex(p.wgsl->data(), p.wgsl->size());

    Json decl = Json::object();
    Json inputs = Json::array();
    {
        Json in0 = Json::object();
        in0.set("source", "live:probe.logits");
        in0.set("var", "logits");
        inputs.push(std::move(in0));
    }
    {
        Json in1 = Json::object();
        in1.set("source", "live:probe.labels");
        in1.set("var", "labels");
        inputs.push(std::move(in1));
    }
    decl.set("inputs", std::move(inputs));

    Json out = Json::object();
    out.set("kind", "tensor");
    Json shape = Json::array();
    shape.push(int64_t(10));
    shape.push(int64_t(10));
    out.set("shape", std::move(shape));
    decl.set("output", std::move(out));

    Json wg = Json::array();
    wg.push(int64_t(1));
    wg.push(int64_t(1));
    wg.push(int64_t(1));
    decl.set("workgroups", std::move(wg));

    Json lim = Json::object();
    lim.set("every", int64_t(1));
    decl.set("limits", std::move(lim));

    p.declaration = std::move(decl);
    return p;
}

// Four points: row k is at (w[k], 2 w[k], 3 w[k]), with the color and the value of its index.
wire::Program points_program(uint32_t request_id, const char* id, const char* scene) {
    wire::Program p;
    p.request_id = request_id;
    p.op = CALIPER_NET_PROGRAM_SET;
    p.id = id;
    p.scene = scene;
    p.wgsl = R"wgsl(
@group(0) @binding(0) var<storage, read> w: array<f32>;
@group(0) @binding(1) var<storage, read_write> positions: array<f32>;
@group(0) @binding(2) var<storage, read_write> colors: array<u32>;
@group(0) @binding(3) var<storage, read_write> values: array<f32>;
@group(0) @binding(4) var<storage, read_write> count: atomic<u32>;

@compute @workgroup_size(4)
fn rows(@builtin(global_invocation_id) id: vec3<u32>) {
    let k = id.x;
    positions[k * 3u] = w[k];
    positions[k * 3u + 1u] = 2.0 * w[k];
    positions[k * 3u + 2u] = 3.0 * w[k];
    colors[k] = k;
    values[k] = f32(k);
    atomicAdd(&count, 1u);
}
)wgsl";
    p.sha256 = caliper_host::sha256_hex(p.wgsl->data(), p.wgsl->size());
    const std::string text = R"({"inputs": [{"var": "w", "source": "live:weights"}],
        "output": {"kind": "geometry", "part": "points", "max_count": 4, "arrays": ["positions", "colors", "values"]},
        "limits": {"every": 1}, "workgroups": [1, 1, 1]})";
    std::string error;
    REQUIRE(Json::parse(text.data(), text.size(), &p.declaration, &error));
    return p;
}

bool no_device() { return caliper_test::force_no_gpu() || !caliper_test::metal_available(); }

struct ServedRun {
    caliper::Session session;

    ServedRun() {
        caliper::ServeOptions options;
        options.port = 0;
        options.script = "producer_test";
        options.control = true;
        options.programs = true;
        session.serve(options);
        REQUIRE(session.serving());
    }
};

// A run with the tensor `weights`, and a viewer with control.
struct ProgramRun : ServedRun {
    const std::vector<float> weights{1.0f, 2.0f, 3.0f, 4.0f};
    caliper_test::TestViewer viewer;

    ProgramRun() {
        auto buffer = caliper_test::make_metal_buffer(weights.data(), weights.size() * sizeof(float));
        REQUIRE(buffer.mtl_buffer != nullptr);
        session.publish("weights", caliper::TensorView::from_metal(buffer.mtl_buffer, 0, caliper::DType::F32, {4}, {},
                                                                   buffer.owner));
        REQUIRE(viewer.connect(caliper::detail::control_stream_url(session)));
    }

    void install(uint32_t request_id, const char* id, const char* scene) {
        REQUIRE(viewer.send(points_program(request_id, id, scene)));
        wire::ProgramState state;
        REQUIRE(viewer.wait_for<wire::ProgramState>(
            &state, [&](const wire::ProgramState& s) { return s.request_id.value_or(0) == request_id; }));
        INFO(state.programs.dump());
        REQUIRE(state.programs.at(state.programs.size() - 1).find("state")->as_string() != "refused");
    }

    // Waits until each program runs and has at least `runs` passes.
    void wait_runs(int64_t runs) {
        REQUIRE(viewer.wait_for<wire::ProgramState>(nullptr, [&](const wire::ProgramState& s) {
            for (const Json& program : s.programs.items()) {
                int64_t count = 0;
                const Json* passes = program.find("runs");
                if (!passes || !passes->get_i64(&count) || count < runs) return false;
                CHECK(program.find("state")->as_string() == "running");
            }
            return true;
        }));
    }

    void wait_scene(const std::string& name) {
        REQUIRE(viewer.wait_for<wire::Views>(nullptr, [&](const wire::Views& views) {
            return std::any_of(views.list.begin(), views.list.end(), [&](const auto& view) {
                return view.name == name && view.kind == CALIPER_NET_KIND_SCENE;
            });
        }));
    }
};

// The text that `call` writes to the standard error.
std::string stderr_of(const std::function<void()>& call) {
    std::unique_ptr<FILE, decltype(&std::fclose)> file(std::tmpfile(), &std::fclose);
    REQUIRE(file);
    std::fflush(stderr);
    const int saved = dup(STDERR_FILENO);
    REQUIRE(saved >= 0);
    REQUIRE(dup2(fileno(file.get()), STDERR_FILENO) == STDERR_FILENO);
    std::exception_ptr error;
    try {
        call();
    } catch (...) {
        error = std::current_exception();
    }
    std::fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);
    if (error) std::rethrow_exception(error);

    std::rewind(file.get());
    std::string text;
    char part[4096];
    while (const size_t size = std::fread(part, 1, sizeof part, file.get())) text.append(part, size);
    return text;
}

}  // namespace

TEST_CASE("program and derive declarations require at least the minimum time_ms before compilation") {
    // An unpublished input keeps valid declarations in the waiting state before any device access.
    wire::Program program;
    Json* limits = nullptr;
    SUBCASE("one pass") {
        program = make_confusion_program(1);
        limits = &program.declaration.set("limits", Json::object());
    }
    SUBCASE("derive half") {
        program.op = CALIPER_NET_PROGRAM_SET;
        program.id = "probe";
        program.piece = Json::object();
        program.bind.set("w", "live:weights");
        program.derive = "@compute @workgroup_size(1) fn run() {}";
        program.manifest.set("inputs", Json::array()).push(Json::object()).set("name", "w");
        limits = &program.manifest.set("derive", Json::object());
        limits->set("passes", Json::array()).push(Json::object()).set("entry", "run");
    }

    Json reply;
    caliper::detail::ProgramManager manager;
    caliper::detail::ProgramCallbacks callbacks;
    callbacks.peer_may_control = [](caliper_net::ConnId) { return true; };
    callbacks.send_peer = [&](caliper_net::ConnId, const wire::Message& message) {
        const auto& state = std::get<wire::ProgramState>(message);
        REQUIRE(state.programs.size() == 1);
        reply = state.programs.at(0);
    };
    manager.set_callbacks(std::move(callbacks));

    // Half the minimum in registry/limits.toml distinguishes the bound from a positivity check.
    constexpr double minimum = 0.01;
    limits->set("time_ms", minimum);
    manager.on_program(1, program);
    REQUIRE(reply.has("state"));
    REQUIRE(reply.find("state")->as_string() == "waiting");

    limits->set("time_ms", minimum / 2);
    manager.on_program(1, program);
    REQUIRE(reply.has("state"));
    REQUIRE(reply.find("state")->as_string() == "refused");
    REQUIRE(reply.has("error"));
    REQUIRE(reply.find("error")->has("code"));
    CHECK(reply.find("error")->find("code")->as_string() == "program.over_limits");
}

TEST_CASE("lazy GPU producer loads on PROGRAM, executes WGSL confusion kernel over MTLBuffer, and supports rebind") {
    if (no_device()) CALIPER_SKIP_NO_GPU("no Metal device");

    ServedRun run;
    auto& sess = run.session;

    // Producer runtime must NOT be loaded before any PROGRAM arrives.
    CHECK_FALSE(sess.producer_loaded());

    // Build deterministic (512, 10) logits and (512,) labels in shared MTLBuffers.
    constexpr size_t N = 512;
    std::vector<float> logits_host(N * 10, 0.0f);
    std::vector<uint32_t> labels_host(N, 0);
    std::array<float, 100> expected1{};
    for (size_t i = 0; i < N; ++i) {
        const uint32_t true_c = static_cast<uint32_t>(i % 10);
        const uint32_t pred_c = (i % 5 == 0) ? ((true_c + 1) % 10) : true_c;
        labels_host[i] = true_c;
        logits_host[i * 10 + pred_c] = 5.0f;
        expected1[true_c * 10 + pred_c] += 1.0f;
    }

    auto buf_logits1 = caliper_test::make_metal_buffer(logits_host.data(), logits_host.size() * sizeof(float));
    auto buf_labels = caliper_test::make_metal_buffer(labels_host.data(), labels_host.size() * sizeof(uint32_t));
    REQUIRE(buf_logits1.mtl_buffer != nullptr);
    REQUIRE(buf_labels.mtl_buffer != nullptr);

    sess.publish("probe.logits", caliper::TensorView::from_metal(buf_logits1.mtl_buffer, 0, caliper::DType::F32,
                                                                 {static_cast<int64_t>(N), 10}, {},
                                                                 buf_logits1.owner));
    sess.publish("probe.labels", caliper::TensorView::from_metal(buf_labels.mtl_buffer, 0, caliper::DType::U32,
                                                                 {static_cast<int64_t>(N)}, {}, buf_labels.owner));
    // Publishing tensors alone must still NOT load libcaliper_producer.dylib.
    CHECK_FALSE(sess.producer_loaded());

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(caliper::detail::control_stream_url(sess)));
    wire::Views init_views;
    REQUIRE(viewer.wait_for<wire::Views>(&init_views));

    // Install the WGSL confusion-matrix program over WebSocket.
    REQUIRE(viewer.send(make_confusion_program(1)));

    // Wait for initial PROGRAM_STATE reply (pending/compiled).
    wire::ProgramState ps_reply;
    REQUIRE(viewer.wait_for<wire::ProgramState>(
        &ps_reply, [](const wire::ProgramState& ps) { return ps.request_id.value_or(0) == 1; }));
    INFO("ps_reply=" << ps_reply.programs.dump());
    REQUIRE(ps_reply.programs.size() == 1);
    CHECK(ps_reply.programs.at(0).find("state")->as_string() != "refused");

    // Run step(): lazily loads libcaliper_producer.dylib, compiles WGSL, dispatches GPU pass, publishes output.
    sess.step();
    CHECK(sess.producer_loaded());

    // Verify PROGRAM_STATE reports running & runs >= 1.
    wire::ProgramState ps_run;
    REQUIRE(viewer.wait_for<wire::ProgramState>(
        &ps_run,
        [](const wire::ProgramState& ps) {
            if (ps.programs.size() != 1) return false;
            const Json& item = ps.programs.at(0);
            const Json* st = item.find("state");
            const Json* runs = item.find("runs");
            int64_t r = 0;
            return st && st->is_string() && st->as_string() == "running" && runs && runs->get_i64(&r) && r >= 1;
        }));

    // Wait for VIEWS announcing `program.probe_confusion`.
    wire::Views prog_views;
    REQUIRE(viewer.wait_for<wire::Views>(
        &prog_views,
        [](const wire::Views& v) {
            for (const auto& vi : v.list) {
                if (vi.name == "program.probe_confusion") return true;
            }
            return false;
        }));

    // Subscribe to `program.probe_confusion` and verify exact (10, 10) confusion matrix.
    wire::Subscribe sub;
    sub.sub = 1;
    sub.view = "program.probe_confusion";
    sub.request_id = 2;
    REQUIRE(viewer.send(sub));

    wire::Snapshot snap1;
    std::shared_ptr<const caliper_net::Bytes> raw1;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &snap1, [](const wire::Snapshot& s) { return s.view == "program.probe_confusion"; }, &raw1));
    CHECK(snap1.data.shape == std::vector<int64_t>{10, 10});
    REQUIRE(snap1.data.size == 100 * sizeof(float));
    std::array<float, 100> got1{};
    std::memcpy(got1.data(), snap1.data.data, 100 * sizeof(float));
    for (size_t k = 0; k < 100; ++k) {
        CHECK(got1[k] == doctest::Approx(expected1[k]));
    }

    // Rebind `probe.logits` to a brand-new MTLBuffer with all-diagonal predictions and step again!
    std::vector<float> logits_host2(N * 10, 0.0f);
    std::array<float, 100> expected2{};
    for (size_t i = 0; i < N; ++i) {
        const uint32_t true_c = static_cast<uint32_t>(i % 10);
        logits_host2[i * 10 + true_c] = 9.0f;
        expected2[true_c * 10 + true_c] += 1.0f;
    }
    auto buf_logits2 = caliper_test::make_metal_buffer(logits_host2.data(), logits_host2.size() * sizeof(float));
    REQUIRE(buf_logits2.mtl_buffer != nullptr);
    sess.publish("probe.logits", caliper::TensorView::from_metal(buf_logits2.mtl_buffer, 0, caliper::DType::F32,
                                                                 {static_cast<int64_t>(N), 10}, {},
                                                                 buf_logits2.owner));
    sess.step();

    wire::Snapshot snap2;
    std::shared_ptr<const caliper_net::Bytes> raw2;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &snap2,
        [&](const wire::Snapshot& s) { return s.view == "program.probe_confusion" && s.seq > snap1.seq; },
        &raw2));
    REQUIRE(snap2.data.size == 100 * sizeof(float));
    std::array<float, 100> got2{};
    std::memcpy(got2.data(), snap2.data.data, 100 * sizeof(float));
    for (size_t k = 0; k < 100; ++k) {
        CHECK(got2[k] == doctest::Approx(expected2[k]));
    }

    // Remove the program cleanly.
    wire::Program rem;
    rem.request_id = 3;
    rem.op = CALIPER_NET_PROGRAM_REMOVE;
    rem.id = "probe_confusion";
    REQUIRE(viewer.send(rem));
    wire::ProgramState ps_empty;
    REQUIRE(viewer.wait_for<wire::ProgramState>(
        &ps_empty, [](const wire::ProgramState& ps) { return ps.programs.size() == 0; }));

    // The producer receives the buffer count of a piece without a change. These elements hold 512 MiB. The producer
    // refuses them before it allocates, and its message names the bytes.
    const auto parsed = [](const std::string& text) {
        Json value;
        std::string error;
        REQUIRE(Json::parse(text.data(), text.size(), &value, &error));
        return value;
    };
    wire::Program piece;
    piece.request_id = 4;
    piece.op = CALIPER_NET_PROGRAM_SET;
    piece.id = "p";
    piece.piece = parsed(R"({"name":"p","version":1,"hash":"sha256:)" + std::string(64, '0') + R"("})");
    piece.manifest = parsed(R"({"resources":[{"id":"r","kind":"buffer","element":"vec4<f32>","count":33554432}],)"
                            R"("derive":{"passes":[{"entry":"run","writes":["r"]}]}})");
    piece.derive = "@compute @workgroup_size(1) fn run() {}";
    REQUIRE(viewer.send(piece));
    wire::ProgramState ps_piece;
    REQUIRE(viewer.wait_for<wire::ProgramState>(
        &ps_piece, [](const wire::ProgramState& ps) { return ps.request_id.value_or(0) == 4; }));
    REQUIRE(ps_piece.programs.size() == 1);
    const Json& refused = ps_piece.programs.at(0);
    CHECK(refused.find("state")->as_string() == "refused");
    REQUIRE(refused.find("error")->is_object());
    CHECK(refused.find("error")->find("code")->as_string() == "program.bad_resource");
    CHECK(refused.find("error")->find("message")->as_string().find("536870912") != std::string::npos);

    viewer.close();
    sess.close();
}

TEST_CASE("a step continues when a view cannot take the output of a program") {
    if (no_device()) CALIPER_SKIP_NO_GPU("no Metal device");
    ProgramRun run;
    REQUIRE(run.session.show(caliper::TensorView::from_vector(run.weights), "room"));
    run.install(1, "first", "room");
    run.install(2, "second", "hall");

    std::string text;
    REQUIRE_NOTHROW(text = stderr_of([&] { run.session.step(); }));
    CHECK(text == "caliper: publishing the output of program first failed: "
                  "\"view 'room' already exists and is not a scene\"\n");
    run.wait_runs(1);
    run.wait_scene("hall");

    // The script reads the reason one time.
    REQUIRE_NOTHROW(text = stderr_of([&] { run.session.step(); }));
    CHECK(text.empty());
    run.wait_runs(2);

    // The program publishes when the name is free.
    run.session.remove("room");
    REQUIRE_NOTHROW(run.session.step());
    run.wait_scene("room");
}

TEST_CASE("the geometry of a program takes the space of its scene and the colors before the values") {
    if (no_device()) CALIPER_SKIP_NO_GPU("no Metal device");
    ProgramRun run;
    caliper::SceneOptions flat;
    flat.is_3d = false;
    run.session.scene("flat", flat);
    run.install(1, "first", "flat");
    REQUIRE_NOTHROW(run.session.step());

    wire::Subscribe sub;
    sub.sub = 1;
    sub.request_id = 2;
    sub.view = "flat";
    REQUIRE(run.viewer.send(sub));
    wire::SceneUpdate update;
    REQUIRE(run.viewer.wait_for<wire::SceneUpdate>(&update));
    CHECK(update.path == "programs/first");
    CHECK(update.names == std::vector<std::string>{"positions", "colors"});
    // The range of the values, then of x and y, and no z.
    CHECK(update.params.find("stats")->dump() == "[0.0,0.0,1.0,4.0,2.0,8.0,0.0,0.0]");
}

TEST_CASE("piece inputs accept distinct tensor types and refuse a repeated type") {
    if (no_device()) CALIPER_SKIP_NO_GPU("no Metal device");
    ProgramRun run;
    wire::Program piece;
    piece.op = CALIPER_NET_PROGRAM_SET;
    piece.id = "typed";
    piece.piece = Json::object();
    piece.piece.set("name", "typed");
    piece.piece.set("version", int64_t(1));
    piece.piece.set("hash", "sha256:" + std::string(64, '0'));
    piece.bind = Json::object();
    piece.bind.set("w", "live:weights");
    piece.draw = "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }";
    auto install = [&](uint32_t request, const char* dtype) {
        piece.request_id = request;
        const std::string manifest = std::string(R"({"inputs":[{"name":"w","kind":"tensor","dtype":")") +
                                     dtype + R"("}]})";
        std::string error;
        REQUIRE(Json::parse(manifest.data(), manifest.size(), &piece.manifest, &error));
        REQUIRE(run.viewer.send(piece));
        wire::ProgramState state;
        REQUIRE(run.viewer.wait_for<wire::ProgramState>(
            &state, [&](const wire::ProgramState& s) { return s.request_id.value_or(0) == request; }));
        REQUIRE(state.programs.size() == 1);
        return state.programs.at(0);
    };
    CHECK(install(1, "f32|i32").find("state")->as_string() == "compiled");
    const auto repeated = install(2, "f32|f32");
    REQUIRE(repeated.find("state")->as_string() == "refused");
    CHECK(repeated.find("error")->find("code")->as_string() == "piece.bad_manifest");
}

CALIPER_GPU_TEST_MAIN()
