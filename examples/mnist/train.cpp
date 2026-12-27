// Canonical Caliper C++ MNIST training program (examples/mnist/train.cpp).
//
// Reuses the shared LibTorch MNIST CNN, dataset lookup, orthonormal projection,
// and training/evaluation helpers from examples/mnist/mnist_common.hpp, watched
// with one caliper::watch(*model, optimizer, watch_opts) call so every MNIST
// demo view and GPU program works across Caliper App, Caliper Web, and optional
// in-process Caliper::Embed rendering (offscreen PNG or native window).
#include "attach_rule.hpp"
#include "mnist_common.hpp"

#include <caliper/torch.hpp>

#if defined(CALIPER_MNIST_HAVE_EMBED)
#  include <caliper/embed.hpp>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <caliper/detail/run_link.hpp>
#include "mnist_viewer.hpp"

namespace fs = std::filesystem;

namespace {

using caliper::detail::sender_pid;
bool window_available();

bool env_no_window() {
    return mnist::read_env("CALIPER_TEST_NO_WINDOW") == "1" ||
           mnist::read_env("CALIPER_HIDDEN") == "1";
}

// The model runner of Caliper App started this program, or a person did with
// the same variables.
bool managed_run() { return !mnist::read_env("CALIPER_RUN_DIR").empty(); }

std::string default_run_mode() {
    if (managed_run()) return "none";
    return window_available() ? "window" : "none";
}

// ---- CLI arguments ----------------------------------------------------------

struct Args {
    std::string mode = default_run_mode();
    std::optional<int64_t> steps;
    std::string device = "auto";
    int epochs = static_cast<int>(mnist::kNumberOfEpochs);
    int64_t batch_size = mnist::kTrainBatchSize;
    int64_t test_batch_size = mnist::kTestBatchSize;
    double lr = mnist::kLearningRate;
    double momentum = mnist::kMomentum;
    double gamma = 1.0;
    int64_t seed = 1;
    std::string data_dir;
    int64_t probe_every = mnist::kProbeEvery;
    int64_t probe_size = mnist::kProbeSize;
    double wait = 120.0;
    bool wait_set = false;
    double pace = 0.0;
    std::optional<double> linger;
    uint16_t port = 0;
    std::string assets;
    std::string url;
    std::string url_file;
    int width = 1280;
    int height = 800;
    std::string png;
    std::string view = "contact";
    bool hidden = false;
    bool watch_activations = false;
    bool probe_series = false;
    bool print_lr = false;
    bool no_eval = false;
    int64_t log_every = 0;
};

void print_usage(const char* prog) {
    std::cout
        << "Usage: " << prog << " [options]\n"
        << "\n"
        << "Train the shared LibTorch MNIST CNN with Caliper::Caliper and optional Caliper::Embed.\n"
        << "\n"
        << "Options:\n"
        << "  --mode <mode>            none | app | attach | connect | offscreen | window\n"
        << "                           (default: none when CALIPER_RUN_DIR is set or without Embed; else window)\n"
        << "  --steps <N>              Stop after N optimizer steps (default: full epochs)\n"
        << "  --device <dev>           auto | mps | cuda | cpu (default: auto)\n"
        << "  --epochs <N>             Number of epochs when --steps is unset (default: 10)\n"
        << "  --batch-size <N>         Training batch size (default: 64)\n"
        << "  --test-batch-size <N>    Test batch size (default: 1000)\n"
        << "  --lr <F>                 SGD learning rate (default: 0.01)\n"
        << "  --momentum <F>           SGD momentum (default: 0.5)\n"
        << "  --gamma <F>              Optional per-epoch learning-rate decay factor (default: 1.0)\n"
        << "  --seed <N>               Random seed (default: 1)\n"
        << "  --data-dir <path>        Directory holding MNIST IDX files (or <dir>/MNIST/raw)\n"
        << "  --probe-every <N>        Steps between fixed-digit probe updates (default: 10)\n"
        << "  --probe-size <N>         Fixed test digits in probe batch (default: 512)\n"
        << "  --wait <sec>             Seconds to wait for a viewer in app/attach mode (default: 120)\n"
        << "  --pace <sec>             Optional pause in seconds after each step (default: 0.0)\n"
        << "  --linger <sec>           Seconds to keep session or window alive after training\n"
        << "  --port <N>               Listening port for serve() (default: 0)\n"
        << "  --assets <dir>           Optional Caliper Web static assets folder for serve()\n"
        << "  --url -                  Read the hub link for --mode connect from standard input\n"
        << "  --url-file <path>        Atomically write the active viewer URL to this file\n"
        << "  --width <px>             Canvas width in offscreen/window mode (default: 1280)\n"
        << "  --height <px>            Canvas height in offscreen/window mode (default: 800)\n"
        << "  --png <path>             Output PNG path for offscreen or window mode\n"
        << "  --view <name>            Live view name for window --png (or 'contact', default: contact)\n"
        << "  --hidden                 Use hidden NSWindow (prohibited activation) in window mode\n"
        << "  --watch-activations      Publish per-module activation views through caliper::watch\n"
        << "  --probe-series           Publish per-digit probe accuracy series (probe.digit_0..3)\n"
        << "  --print-lr               Print 'lr <val> step <step>' whenever effective lr changes\n"
        << "  --no-eval                Skip full test-split evaluation after epochs and at completion\n"
        << "  --log-every <N>          Print 'step <n> loss <v>' every N steps (default: 0)\n"
        << "  -h, --help               Show this help message\n";
}

bool parse_args(int argc, char** argv, Args* args, int* exit_code) {
    auto need_value = [&](int& i, const char* flag) -> std::optional<std::string> {
        if (i + 1 >= argc) {
            std::cerr << "error: " << flag << " requires a value\n";
            *exit_code = 2;
            return std::nullopt;
        }
        return std::string(argv[++i]);
    };

    try {
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "-h" || a == "--help") {
                print_usage(argv[0]);
                *exit_code = 0;
                return false;
            } else if (a == "--mode") {
                auto v = need_value(i, "--mode");
                if (!v) return false;
                args->mode = *v;
            } else if (a == "--steps") {
                auto v = need_value(i, "--steps");
                if (!v) return false;
                args->steps = std::stoll(*v);
            } else if (a == "--device") {
                auto v = need_value(i, "--device");
                if (!v) return false;
                args->device = *v;
            } else if (a == "--epochs") {
                auto v = need_value(i, "--epochs");
                if (!v) return false;
                args->epochs = std::stoi(*v);
            } else if (a == "--batch-size") {
                auto v = need_value(i, "--batch-size");
                if (!v) return false;
                args->batch_size = std::stoll(*v);
            } else if (a == "--test-batch-size") {
                auto v = need_value(i, "--test-batch-size");
                if (!v) return false;
                args->test_batch_size = std::stoll(*v);
            } else if (a == "--lr") {
                auto v = need_value(i, "--lr");
                if (!v) return false;
                args->lr = std::stod(*v);
            } else if (a == "--momentum") {
                auto v = need_value(i, "--momentum");
                if (!v) return false;
                args->momentum = std::stod(*v);
            } else if (a == "--gamma") {
                auto v = need_value(i, "--gamma");
                if (!v) return false;
                args->gamma = std::stod(*v);
            } else if (a == "--seed") {
                auto v = need_value(i, "--seed");
                if (!v) return false;
                args->seed = std::stoll(*v);
            } else if (a == "--data-dir") {
                auto v = need_value(i, "--data-dir");
                if (!v) return false;
                args->data_dir = *v;
            } else if (a == "--probe-every") {
                auto v = need_value(i, "--probe-every");
                if (!v) return false;
                args->probe_every = std::stoll(*v);
            } else if (a == "--probe-size") {
                auto v = need_value(i, "--probe-size");
                if (!v) return false;
                args->probe_size = std::stoll(*v);
            } else if (a == "--wait") {
                auto v = need_value(i, "--wait");
                if (!v) return false;
                args->wait = std::stod(*v);
                args->wait_set = true;
            } else if (a == "--pace") {
                auto v = need_value(i, "--pace");
                if (!v) return false;
                args->pace = std::stod(*v);
            } else if (a == "--linger") {
                auto v = need_value(i, "--linger");
                if (!v) return false;
                args->linger = std::stod(*v);
            } else if (a == "--port") {
                auto v = need_value(i, "--port");
                if (!v) return false;
                const long p = std::stol(*v);
                if (p < 0 || p > 65535) {
                    std::cerr << "error: --port must be in 0..65535\n";
                    *exit_code = 2;
                    return false;
                }
                args->port = static_cast<uint16_t>(p);
            } else if (a == "--assets") {
                auto v = need_value(i, "--assets");
                if (!v) return false;
                args->assets = *v;
            } else if (a == "--url" || a == "--connect") {
                auto v = need_value(i, a.c_str());
                if (!v) return false;
                // Each user of the computer can read the arguments of a process, thus a link is never one.
                if (*v != "-") {
                    std::cerr << "error: " << a << " accepts only -, which reads the hub link from standard input\n";
                    *exit_code = 2;
                    return false;
                }
                std::getline(std::cin, args->url);
            } else if (a == "--url-file") {
                auto v = need_value(i, "--url-file");
                if (!v) return false;
                args->url_file = *v;
            } else if (a == "--width") {
                auto v = need_value(i, "--width");
                if (!v) return false;
                args->width = std::stoi(*v);
            } else if (a == "--height") {
                auto v = need_value(i, "--height");
                if (!v) return false;
                args->height = std::stoi(*v);
            } else if (a == "--png") {
                auto v = need_value(i, "--png");
                if (!v) return false;
                args->png = *v;
            } else if (a == "--view") {
                auto v = need_value(i, "--view");
                if (!v) return false;
                args->view = *v;
            } else if (a == "--hidden") {
                args->hidden = true;
            } else if (a == "--watch-activations") {
                args->watch_activations = true;
            } else if (a == "--probe-series") {
                args->probe_series = true;
            } else if (a == "--print-lr") {
                args->print_lr = true;
            } else if (a == "--no-eval") {
                args->no_eval = true;
            } else if (a == "--log-every") {
                auto v = need_value(i, "--log-every");
                if (!v) return false;
                args->log_every = std::stoll(*v);
            } else {
                std::cerr << "error: unknown option: " << a << "\n";
                *exit_code = 2;
                return false;
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "error: invalid numeric argument: " << e.what() << "\n";
        *exit_code = 2;
        return false;
    }

    if (args->mode != "none" && args->mode != "app" && args->mode != "attach" &&
        args->mode != "connect" && args->mode != "offscreen" && args->mode != "window") {
        std::cerr << "error: invalid --mode '" << args->mode
                  << "' (expected none, app, attach, connect, offscreen, or window)\n";
        *exit_code = 2;
        return false;
    }
    if (args->mode == "connect" && args->url.empty()) {
        std::cerr << "error: --mode connect requires --url - and a hub link on standard input\n";
        *exit_code = 2;
        return false;
    }
    if (args->mode != "connect" && !args->url.empty()) {
        std::cerr << "error: --url is only valid with --mode connect\n";
        *exit_code = 2;
        return false;
    }
    if (args->steps.has_value() && *args->steps < 1) {
        std::cerr << "error: --steps must be >= 1\n";
        *exit_code = 2;
        return false;
    }
    if (args->epochs < 1 || args->batch_size < 1 || args->test_batch_size < 1 ||
        args->probe_size < 1 || args->probe_every < 1 || args->width < 1 || args->height < 1) {
        std::cerr << "error: epochs, batch sizes, probe sizes, and canvas dimensions must be >= 1\n";
        *exit_code = 2;
        return false;
    }
    if (args->lr <= 0.0 || !std::isfinite(args->lr) || args->momentum < 0.0 ||
        !std::isfinite(args->momentum) || args->gamma <= 0.0 || !std::isfinite(args->gamma)) {
        std::cerr << "error: --lr, --momentum, and --gamma must be valid finite numbers\n";
        *exit_code = 2;
        return false;
    }
    if (!std::isfinite(args->wait) || args->wait < 0.0 || !std::isfinite(args->pace) || args->pace < 0.0 ||
        (args->linger.has_value() && (!std::isfinite(*args->linger) || *args->linger < 0.0))) {
        std::cerr << "error: --wait, --pace, and --linger must be finite numbers >= 0\n";
        *exit_code = 2;
        return false;
    }
    if (args->log_every < 0) {
        std::cerr << "error: --log-every must be >= 0\n";
        *exit_code = 2;
        return false;
    }
    if (args->mode == "window") {
        if (args->view.empty()) {
            std::cerr << "error: --view must not be empty\n";
            *exit_code = 2;
            return false;
        }
        const bool is_non_texture =
            args->view == "loss" || args->view == "lr" || args->view == "accuracy" ||
            args->view == "fc1.weight.hist" || args->view.rfind("probe.digit_", 0) == 0 ||
            (args->view.size() >= 5 && args->view.compare(args->view.size() - 5, 5, ".hist") == 0);
        if (is_non_texture) {
            std::cerr << "error: --view '" << args->view
                      << "' is not a texture-backed view in --mode window "
                         "(use contact, conv1.filters, conv1.act, conv1.probe_act, embedding, or model)\n";
            *exit_code = 2;
            return false;
        }
    }
    return true;
}

torch::Device resolve_device(const std::string& name, std::string* label_out) {
    if (name == "auto") {
        torch::Device candidate(torch::kCPU);
        std::string label = "cpu";
        if (mnist::mps_available()) {
            candidate = torch::Device(torch::kMPS);
            label = "mps";
        }
        if (candidate.is_cpu() && torch::cuda::is_available()) {
            candidate = torch::Device(torch::kCUDA);
            label = "cuda";
        }
        if (!candidate.is_cpu()) {
            std::string err;
            if (!mnist::verify_device_ops(candidate, &err)) {
                std::cerr << "mnist_train: device " << label
                          << " unsupported by installed LibTorch ops, using cpu: " << err << "\n";
                candidate = torch::Device(torch::kCPU);
                label = "cpu";
            }
        }
        *label_out = label;
        return candidate;
    }
    if (name == "mps") {
        mnist::require_mps();
        *label_out = "mps";
        return torch::Device(torch::kMPS);
    }
    if (name == "cuda") {
        if (!torch::cuda::is_available()) {
            throw std::runtime_error("--device cuda requested, but CUDA is unavailable");
        }
        *label_out = "cuda";
        return torch::Device(torch::kCUDA);
    }
    if (name == "cpu") {
        *label_out = "cpu";
        return torch::Device(torch::kCPU);
    }
    throw std::invalid_argument("unknown --device '" + name + "' (expected auto, mps, cuda, or cpu)");
}

struct TrainResult {
    int64_t steps = 0;
    double elapsed_s = 0.0;
    double train_loss = std::nan("");
    double test_loss = std::nan("");
    double test_acc = 0.0;
};

struct StepHookData {
    int64_t step = 0;
    float loss = 0.0f;
    float accuracy = 0.0f;
    const mnist::ProbeOutput* probe = nullptr;
};

TrainResult run_training(mnist::Net& model,
                         torch::optim::SGD& optimizer,
                         mnist::MnistBundle& bundle,
                         const torch::Tensor& proj,
                         const torch::Device& device,
                         const Args& args,
                         const std::function<void(const StepHookData&)>& on_step,
                         const std::function<bool()>& should_stop) {
    const std::string probe_act_view = args.watch_activations ? "conv1.probe_act" : "conv1.act";
    auto emit_probe = [&](bool force_emit, mnist::ProbeOutput* out_probe) {
        mnist::ProbeOutput probe = mnist::run_probe(model, bundle.probe_x);

        caliper::ShowOptions act_opts;
        act_opts.dims = {"channel", "height", "width"};
        act_opts.data_view_json = R"({"tile":"channel"})";
        if (force_emit) act_opts.rate_hz = 0.0;
        caliper::show(probe.conv1_act0, probe_act_view, act_opts);

        caliper::PointsOptions pts_opts;
        pts_opts.classes = 10;
        if (force_emit) pts_opts.rate_hz = 0.0;
        caliper::points(probe.hidden.matmul(proj), bundle.probe_y, "embedding", pts_opts);

        caliper::publish("probe.logits", probe.log_probs.to(torch::kFloat32).contiguous());

        if (args.probe_series) {
            auto preds = probe.log_probs.argmax(1);
            for (int d = 0; d < 4; ++d) {
                auto mask = bundle.probe_y.eq(d);
                if (mask.any().item<bool>()) {
                    auto acc_d = preds.masked_select(mask).eq(d).to(torch::kFloat32).mean();
                    caliper::series(acc_d, "probe.digit_" + std::to_string(d));
                }
            }
        }
        if (out_probe != nullptr) {
            *out_probe = std::move(probe);
        }
    };

    int64_t step = 0;
    double last_loss = std::nan("");
    std::optional<double> last_lr;
    bool stopped_early = false;
    const auto t0 = std::chrono::steady_clock::now();
    model->train();

    for (int epoch = 1; epoch <= args.epochs; ++epoch) {
        bool stopped = false;
        for (auto& batch : *bundle.train_loader) {
            if (should_stop && should_stop()) {
                stopped_early = true;
                stopped = true;
                break;
            }
            torch::Tensor data = batch.data.to(device);
            torch::Tensor targets = batch.target.to(device);
            const mnist::BatchMetrics bm = mnist::train_batch(model, optimizer, data, targets);

            ++step;
            const bool is_final = args.steps.has_value() && step >= *args.steps;
            last_loss = static_cast<double>(bm.loss);

            caliper::series(static_cast<double>(bm.accuracy), "accuracy");

            caliper::ShowOptions filter_opts;
            filter_opts.cmap = "rdbu";
            filter_opts.dims = {"filter", "height", "width"};
            filter_opts.data_view_json = R"({"tile":"filter"})";
            if (is_final) filter_opts.rate_hz = 0.0;
            caliper::show(model->conv1->weight.detach().squeeze(1), "conv1.filters", filter_opts);

            caliper::HistogramOptions hist_opts;
            if (is_final) hist_opts.rate_hz = 0.0;
            caliper::histogram(model->fc1->weight.detach(), "fc1.weight.hist", hist_opts);

            std::optional<mnist::ProbeOutput> probe_snap;
            if (step == 1 || step % args.probe_every == 0 || is_final) {
                probe_snap.emplace();
                emit_probe(is_final, &(*probe_snap));
            }

            if (args.log_every > 0 && step % args.log_every == 0) {
                std::printf("step %lld loss %.6f\n", static_cast<long long>(step), last_loss);
                std::fflush(stdout);
            }
            if (args.print_lr && !optimizer.param_groups().empty()) {
                const double cur_lr = optimizer.param_groups()[0].options().get_lr();
                if (!last_lr.has_value() ||
                    std::abs(cur_lr - *last_lr) > 1e-12 * (std::max)(1.0, std::abs(cur_lr))) {
                    std::printf("lr %.6g step %lld\n", cur_lr, static_cast<long long>(step));
                    std::fflush(stdout);
                    last_lr = cur_lr;
                }
            }

            if (on_step) {
                StepHookData hook{step, bm.loss, bm.accuracy, probe_snap ? &(*probe_snap) : nullptr};
                on_step(hook);
            }

            if (args.pace > 0.0) {
                std::this_thread::sleep_for(std::chrono::duration<double>(args.pace));
            }
            if (is_final) {
                stopped = true;
                break;
            }
        }

        if (stopped) break;

        if (args.gamma != 1.0) {
            for (auto& group : optimizer.param_groups()) {
                group.options().set_lr(group.options().get_lr() * args.gamma);
            }
        }

        if (!args.no_eval) {
            const mnist::EvalMetrics ev =
                mnist::evaluate_dataset(model, *bundle.test_loader, bundle.test_size, device, should_stop);
            if (ev.cancelled) {
                stopped_early = true;
                break;
            }
            std::printf("epoch %d/%d  step %lld  train_loss %.4f  test_loss %.4f  test_acc %.2f%%\n",
                        epoch, args.epochs, static_cast<long long>(step), last_loss, ev.loss,
                        100.0 * ev.accuracy);
            std::fflush(stdout);
        } else {
            std::printf("epoch %d/%d  step %lld  train_loss %.4f\n",
                        epoch, args.epochs, static_cast<long long>(step), last_loss);
            std::fflush(stdout);
        }
    }

    mnist::sync_device(device);
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double test_loss = std::nan("");
    double test_acc = std::nan("");
    if (!args.no_eval && !stopped_early && !(should_stop && should_stop())) {
        const mnist::EvalMetrics final_ev =
            mnist::evaluate_dataset(model, *bundle.test_loader, bundle.test_size, device, should_stop);
        if (!final_ev.cancelled) {
            test_loss = final_ev.loss;
            test_acc = final_ev.accuracy;
        }
    }
    return {step, elapsed, last_loss, test_loss, test_acc};
}

bool wait_for_viewer(double timeout_s, const std::function<void()>& poll_cb = nullptr,
                     bool attach_mode = false) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>((std::max)(0.0, timeout_s)));
    for (;;) {
        if (poll_cb) poll_cb();
        auto& session = caliper::default_session();
        if (attach_mode ? mnist::attach_ready(session) : session.attached() > 0) return true;
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void linger_session(double linger_s, int64_t final_step) {
    if (linger_s <= 0.0) return;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(linger_s));
    while (std::chrono::steady_clock::now() < deadline) {
        if (!caliper::paused()) {
            caliper::step(final_step);  // Requests and pauses go on. No step runs, thus the count stays.
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

struct Presentation {
    const Args& args;
    caliper::Session& sess;
    bool is_hidden;
    double effective_linger;
    const std::string& probe_act_view;
    double core_wait_s;
    std::function<void(const std::function<void(const StepHookData&)>&, const std::function<bool()>&)> train;

    int run_window();
#if defined(CALIPER_MNIST_HAVE_EMBED)
    bool run_attached(caliper::embed::Core&, int& rc);
#endif
};
#if defined(CALIPER_MNIST_HAVE_EMBED)

bool is_no_gpu_error(const std::string& err) {
    return err.find("no Metal device") != std::string::npos ||
           err.find("no Vulkan") != std::string::npos ||
           err.find("could not start") != std::string::npos ||
           err.find("CALIPER_TEST_RENDERER_FAIL") != std::string::npos;
}

caliper::embed::CoreOptions make_core_options(std::optional<fs::path>* temp_data_dir) {
    caliper::embed::CoreOptions opts;
    if (std::string env_data = mnist::read_env("CALIPER_DATA_DIR"); !env_data.empty()) {
        opts.data_dir = env_data;
    } else if (env_no_window()) {
        // Avoid tripping the app-data guard when CALIPER_TEST_NO_WINDOW=1 is set without CALIPER_DATA_DIR.
        std::error_code ec;
        const fs::path base = fs::temp_directory_path(ec);
        if (!ec && !base.empty()) {
            const fs::path tmp = base / ("caliper-mnist-train-" + std::to_string(sender_pid()));
            fs::create_directories(tmp, ec);
            if (!ec) {
                opts.data_dir = tmp.string();
                if (temp_data_dir != nullptr) *temp_data_dir = tmp;
            }
        }
    }
    return opts;
}

struct TempDirGuard {
    std::optional<fs::path> dir;
    ~TempDirGuard() {
        if (!dir.has_value()) return;
        std::error_code ec;
        fs::remove_all(*dir, ec);
    }
};

void show_embedding(caliper::embed::Core&, const StepHookData&, const torch::Tensor&, const torch::Tensor&);

// Direct cross-platform live-view feeder for Caliper::Embed when live network/shm
// attachment is unavailable (for example on Windows).
struct DirectEmbedFeeder {
    caliper::embed::Core& core;
    mnist::Net& model;
    const torch::Tensor& probe_y_cpu;
    const torch::Tensor& proj;
    std::string probe_act_view = "conv1.act";
    std::vector<float> loss_hist;
    std::vector<float> acc_hist;

    void push_step(const StepHookData& hook) {
        loss_hist.push_back(hook.loss);
        acc_hist.push_back(hook.accuracy);

        caliper::embed::LiveApplyOptions sopts;
        sopts.step = hook.step;
        core.show_series("loss", caliper::TensorView::from_vector(loss_hist),
                         static_cast<uint64_t>(loss_hist.size()), sopts);
        core.show_series("accuracy", caliper::TensorView::from_vector(acc_hist),
                         static_cast<uint64_t>(acc_hist.size()), sopts);

        torch::NoGradGuard ng;
        auto w = model->conv1->weight.detach().squeeze(1).to(torch::kCPU).to(torch::kFloat32).contiguous();
        const float wmax = (std::max)(w.abs().max().item<float>(), 1e-6f);
        auto filt_mosaic = mnist::build_mosaic(w / wmax, mnist::kTileRows, mnist::kTileCols,
                                               mnist::kFilterScale, mnist::kTilePad, 0.0f)
                               .contiguous();
        caliper::embed::LiveApplyOptions fopts;
        fopts.cmap = "rdbu";
        fopts.vmin = -1.0f;
        fopts.vmax = 1.0f;
        fopts.step = hook.step;
        core.show_heatmap("conv1.filters",
                          caliper::TensorView::from_cpu(filt_mosaic.data_ptr<float>(),
                                                        caliper::DType::F32,
                                                        {filt_mosaic.size(0), filt_mosaic.size(1)}),
                          fopts);

        auto fc1 = model->fc1->weight.detach().to(torch::kCPU).to(torch::kFloat32).contiguous();
        const float* fp = fc1.data_ptr<float>();
        const int64_t fn = fc1.numel();
        if (fn > 0) {
            float lo = fp[0];
            float hi = fp[0];
            for (int64_t i = 1; i < fn; ++i) {
                lo = (std::min)(lo, fp[i]);
                hi = (std::max)(hi, fp[i]);
            }
            if (hi <= lo) hi = lo + 1e-6f;
            constexpr int kBins = 40;
            std::vector<float> bins(static_cast<size_t>(kBins), 0.0f);
            const float inv = static_cast<float>(kBins) / (hi - lo);
            for (int64_t i = 0; i < fn; ++i) {
                int b = static_cast<int>((fp[i] - lo) * inv);
                if (b < 0) b = 0;
                if (b >= kBins) b = kBins - 1;
                bins[static_cast<size_t>(b)] += 1.0f;
            }
            core.show_histogram("fc1.weight.hist", caliper::TensorView::from_vector(bins), lo, hi, sopts);
        }

        if (hook.probe != nullptr) {
            auto act_cpu = hook.probe->conv1_act0.to(torch::kCPU).to(torch::kFloat32).contiguous();
            const float amax = (std::max)(act_cpu.max().item<float>(), 1e-6f);
            auto act_mosaic = mnist::build_mosaic(act_cpu / amax, mnist::kTileRows, mnist::kTileCols,
                                                  mnist::kActScale, mnist::kTilePad, 0.0f)
                                  .contiguous();
            caliper::embed::LiveApplyOptions aopts;
            aopts.cmap = "viridis";
            aopts.vmin = 0.0f;
            aopts.vmax = 1.0f;
            aopts.step = hook.step;
            core.show_heatmap(probe_act_view,
                              caliper::TensorView::from_cpu(act_mosaic.data_ptr<float>(),
                                                            caliper::DType::F32,
                                                            {act_mosaic.size(0), act_mosaic.size(1)}),
                              aopts);

            show_embedding(core, hook, proj, probe_y_cpu);
        }
        core.frame();
    }
};

#endif  // CALIPER_MNIST_HAVE_EMBED

}  // namespace

#include "mnist_presentation.hpp"

int main(int argc, char** argv) {
    Args args;
    int parse_exit = 0;
    if (!parse_args(argc, argv, &args, &parse_exit)) {
        return parse_exit;
    }

    try {
        std::string device_label;
        const torch::Device device = resolve_device(args.device, &device_label);
        torch::manual_seed(args.seed);
        std::cout << "device " << device_label << ", torch " << TORCH_VERSION << ", mode "
                  << args.mode << std::endl;

        const std::string data_dir = mnist::find_mnist_dir(args.data_dir);
        if (data_dir.empty()) {
            std::cerr << "MNIST dataset not found (expected IDX files under "
                      << mnist::expected_cache_path(args.data_dir)
                      << "). Run 'python -m caliper.examples.mnist --mode none --steps 1' "
                         "or pass --data-dir / set CALIPER_MNIST_DATA_DIR.\n";
            return 2;
        }

        auto bundle = mnist::load_mnist_bundle(
            data_dir, device, args.batch_size, args.test_batch_size, args.probe_size);
        if (!bundle.probe_x.defined() || bundle.probe_x.size(0) == 0) {
            std::cerr << "error: MNIST test split is empty\n";
            return 1;
        }
        const torch::Tensor proj = mnist::make_orthonormal_projection(50, 3).to(device);

        // Publish fixed probe tensors before connect/serve/watch so fast-attaching clients
        // reading CALIPER_RUN_LINK_FILE see probe.* immediately on connect.
        const torch::Tensor probe_images =
            (bundle.probe_x.squeeze(1) * static_cast<float>(mnist::kMnistStd) +
             static_cast<float>(mnist::kMnistMean))
                .clamp(0.0f, 1.0f)
                .to(torch::kFloat32)
                .contiguous();
        caliper::publish("probe.images", probe_images);
        caliper::publish("probe.labels", bundle.probe_y.to(torch::kInt32).contiguous());
        caliper::publish(
            "probe.logits",
            torch::zeros({bundle.probe_x.size(0), 10},
                         torch::TensorOptions().dtype(torch::kFloat32).device(device)));

        // Configure explicit hub or local shm transport before caliper::watch().
        if (args.mode == "connect") {
            caliper::ConnectOptions copts;
            copts.script = "mnist_train";
            copts.control = true;
            copts.programs = true;
            caliper::connect(args.url, copts);
            const int wait_ms = static_cast<int>((std::max)(5.0, args.wait) * 1000.0);
            if (!caliper::default_session().wait_connected(wait_ms)) {
                std::cerr << "error: failed to connect to the hub of --url\n";
                caliper::close();
                return 3;
            }
        } else if (args.mode == "attach") {
            if (!mnist::open_local()) return 2;
        }

        mnist::Net model;
        model->to(device);
        torch::optim::SGD optimizer(
            model->parameters(),
            torch::optim::SGDOptions(args.lr).momentum(args.momentum));

        // --8<-- [start:watch]
        caliper::WatchOptions watch_opts;
        watch_opts.activations = args.watch_activations;
        watch_opts.groups = false;
        if (args.mode != "connect") {
            caliper::ServeOptions sopts;
            sopts.port = args.port;
            sopts.script = "mnist_train";
            sopts.assets_dir = args.assets;
            sopts.control = true;
            sopts.programs = true;
            watch_opts.serve_options = sopts;
        }
        auto watch = caliper::watch(*model, optimizer, watch_opts);
        // --8<-- [end:watch]

        auto& sess = caliper::default_session();
        if (sess.serving() && !args.url_file.empty()) {
            std::string werr;
            if (!caliper::detail::write_run_link(args.url_file, sess.url() + "\n", &werr)) {
                std::cerr << "error: failed to write --url-file '" << args.url_file
                          << "': " << werr << "\n";
                watch.remove();
                caliper::close();
                return 1;
            }
        }

        const bool is_hidden = args.hidden || env_no_window();
        const double effective_linger =
            args.linger.has_value()
                ? *args.linger
                : ((args.mode == "window" && !is_hidden) ? 3.0 : 0.0);
        const std::string probe_act_view = args.watch_activations ? "conv1.probe_act" : "conv1.act";
        const double core_wait_s = args.wait_set ? (std::max)(15.0, args.wait) : 15.0;

        TrainResult result;
        int rc = 0;
        Presentation presentation{args, sess, is_hidden, effective_linger, probe_act_view, core_wait_s,
            [&](const auto& on_step, const auto& stop) {
                result = run_training(model, optimizer, bundle, proj, device, args, on_step, stop);
            }};

        if (args.mode == "app") {
            // The output of a managed run is a log, thus the link stays in the
            // link file that Session::serve() writes.
            std::cout << "stream " << sess.session_id() << " (pid " << sender_pid()
                      << "): in Caliper, press F4 (Attach to process) and open this script's row"
                      << (managed_run() ? std::string() : ", or open " + sess.url()) << std::endl;
            if (!wait_for_viewer(args.wait)) {
                std::cerr << "Caliper did not attach within " << std::fixed << std::setprecision(0)
                          << args.wait << " s\n";
                rc = 3;
            } else {
                result = run_training(model, optimizer, bundle, proj, device, args, nullptr, nullptr);
                linger_session(effective_linger, result.steps);
            }
        } else if (args.mode == "attach") {
            mnist::LocalViewer viewer(sess, is_hidden, argc > 0 ? argv[0] : nullptr);
            auto reap_viewer = [&] { viewer.poll(); };
            const double attach_wait = args.wait > 0.0 ? args.wait : 15.0;
            if (!wait_for_viewer(attach_wait, reap_viewer, true)) {
                std::cerr << viewer.timeout_notice();
                std::cerr << std::fixed << std::setprecision(0) << attach_wait << " s\n";
                rc = 3;
            } else {
                result = run_training(model, optimizer, bundle, proj, device, args, nullptr, nullptr);
                linger_session(effective_linger, result.steps);
                reap_viewer();
            }
        } else if (args.mode == "connect") {
            std::cout << "stream " << sess.session_id() << " (pid " << sender_pid()
                      << "): connected to the hub of --url" << std::endl;
            result = run_training(model, optimizer, bundle, proj, device, args, nullptr, nullptr);
            linger_session(effective_linger, result.steps);
        } else if (args.mode == "offscreen") {
#if defined(CALIPER_MNIST_HAVE_EMBED)
            TempDirGuard temp_guard;
            caliper::embed::Core core(make_core_options(&temp_guard.dir));
            if (!core.attach_offscreen(args.width, args.height, 1.0f)) {
                const std::string err = core.last_error();
                std::cerr << "offscreen attach failed: " << err << "\n";
                rc = is_no_gpu_error(err) ? 77 : 1;
            } else {
                const bool attached_stream = presentation.run_attached(core, rc);
                if (!attached_stream) {
                    DirectEmbedFeeder feeder{core, model, bundle.probe_y_cpu, proj, probe_act_view, {}, {}};
                    result = run_training(
                        model, optimizer, bundle, proj, device, args,
                        [&](const StepHookData& hook) { feeder.push_step(hook); }, nullptr);
                }

                if (rc == 0) {
                    if (!args.png.empty()) {
                        const fs::path png_path = fs::u8path(args.png);
                        if (png_path.has_parent_path()) {
                            std::error_code ec;
                            fs::create_directories(png_path.parent_path(), ec);
                        }
                        if (!core.render_png(args.png, 5)) {
                            std::cerr << "error: render_png failed: " << core.last_error() << "\n";
                            rc = 1;
                        }
                    } else {
                        core.pump_frames(5);
                    }
                }
                if (attached_stream) core.detach();
            }
            core.shutdown();
#else
            std::cerr << "error: mnist_train was built without Caliper::Embed support\n";
            rc = 2;
#endif
        } else if (args.mode == "window") {
            rc = presentation.run_window();
        } else {
            result = run_training(model, optimizer, bundle, proj, device, args, nullptr, nullptr);
            linger_session(effective_linger, result.steps);
        }

        watch.remove();
        caliper::close();

        if (rc != 0) return rc;

        const double rate = static_cast<double>(result.steps) / (std::max)(result.elapsed_s, 1e-9);
        if (std::isfinite(result.test_loss)) {
            std::printf(
                "done  steps=%lld  elapsed=%.2fs  rate=%.1f steps/s  train_loss=%.4f  "
                "test_loss=%.4f  test_acc=%.2f%%\n",
                static_cast<long long>(result.steps), result.elapsed_s, rate, result.train_loss,
                result.test_loss, 100.0 * result.test_acc);
        } else {
            std::printf("done  steps=%lld  elapsed=%.2fs  rate=%.1f steps/s  train_loss=%.4f\n",
                        static_cast<long long>(result.steps), result.elapsed_s, rate,
                        result.train_loss);
        }
        std::fflush(stdout);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        caliper::close();
        return 1;
    }
}
