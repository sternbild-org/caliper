#pragma once
namespace {
bool window_available() { return false; }

int Presentation::run_window() {
    std::cerr << "error: --mode window requires Caliper::Embed on macOS\n";
    return 2;
}

#if defined(CALIPER_MNIST_HAVE_EMBED)
// Without a local stream, the trainer supplies the offscreen frames directly.
bool Presentation::run_attached(caliper::embed::Core&, int&) { return false; }
void show_embedding(caliper::embed::Core&, const StepHookData&, const torch::Tensor&, const torch::Tensor&) {}
#endif
}
