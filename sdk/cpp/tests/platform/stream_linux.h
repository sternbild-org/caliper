// Records CUDA writes and host reads for the Caliper C++ stream tests.
#pragma once
#include "torch_support.h"
#include "test_viewer_helper.h"
#include "support/gpu_skip.h"

std::string mapped_slot_folder(int ordinal);

namespace {

struct Observation {
    std::atomic<int> host_reads{0};
    std::atomic<int> begins{0};
    std::atomic<int> writes{0};
    std::array<uintptr_t, 3> addresses{};
    bool fail = false;
};

// Observe the real adapter at its two boundaries. A CPU slot copier can
// produce the same bytes, but cannot supply these CUDA destination tensors.
struct ObservedWrite final : caliper::detail::StreamWrite {
    std::unique_ptr<caliper::detail::StreamWrite> writer;
    std::shared_ptr<Observation> trace;

    void enqueue(const caliper::detail::StreamSlot& dst, caliper::TensorView& input,
                 caliper::TensorView* aux) override {
        ++trace->writes;
        writer->enqueue(dst, input, aux);
        auto& real = dynamic_cast<caliper::detail::TorchWrite&>(*writer);
        size_t i = 0;
        for (const auto& t : {real.payload, real.labels, real.stats}) {
            if (t.defined()) {
                REQUIRE(t.is_cuda());
                CHECK(t.get_device() == input.device.index);
                trace->addresses[i] = reinterpret_cast<uintptr_t>(t.data_ptr());
            }
            ++i;
        }
        auto track = [&](caliper::TensorView& view) {
            auto* observation = view.to_cpu.target<caliper::detail::StreamObservation>();
            REQUIRE(observation);
            observation->host = [read = observation->host, log = trace] {
                ++log->host_reads;
                return read();
            };
        };
        track(input);
        if (aux && aux->device.is_cuda()) track(*aux);
        // Fail after the real kernels and their event. The session must give
        // the slot back when the event completes, and never publish it.
        if (trace->fail) throw std::runtime_error("injected failure after the slot write");
    }

    caliper::detail::Completion query() noexcept override { return writer->query(); }
};

caliper::TensorView observe(const torch::Tensor& x, const std::shared_ptr<Observation>& trace) {
    auto tv = caliper::from_torch(x);
    auto* stage = tv.to_cpu.target<caliper::detail::StreamStage>();
    REQUIRE(stage);
    stage->host = [trace, read = stage->host] {
        ++trace->host_reads;
        return read();
    };
    stage->begin = [trace, begin = stage->begin](const auto& input, const auto* aux) {
        ++trace->begins;
        auto op = std::make_unique<ObservedWrite>();
        op->writer = begin(input, aux);
        op->trace = trace;
        return op;
    };
    return tv;
}

}  // namespace
