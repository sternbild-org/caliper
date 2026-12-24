#pragma once
// test_cpp_torch.cpp: tests for header-only <caliper/torch.hpp> (from_torch on
// CPU and zero-copy MPS, GPU program on MPS torch::Tensors, and one-line
// caliper::watch(model, optimizer) on Conv2d + Linear).
#include <caliper/torch.hpp>


// LibTorch's c10 logging defines CHECK(...); undefine it before doctest.h.
#ifdef CHECK
#  undef CHECK
#endif
#include <doctest/doctest.h>
#include "caliper/live_net.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "protocol/base/sha256.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace wire = caliper_net::wire;
using caliper_net::Json;

namespace {

struct TinyConvNetImpl : torch::nn::Module {
    torch::nn::Conv2d conv1{nullptr};
    torch::nn::Linear fc1{nullptr};

    TinyConvNetImpl() {
        conv1 = register_module("conv1", torch::nn::Conv2d(torch::nn::Conv2dOptions(1, 4, 3).padding(1)));
        fc1 = register_module("fc1", torch::nn::Linear(4 * 4 * 4, 10));
    }

    torch::Tensor forward(torch::Tensor x) {
        x = torch::relu(conv1->forward(x));
        x = x.reshape({x.size(0), -1});
        return fc1->forward(x);
    }
};
TORCH_MODULE(TinyConvNet);

const char* kMpsConfusionWgsl = R"wgsl(
@group(0) @binding(0) var<storage, read> logits: array<f32>;
@group(0) @binding(1) var<storage, read> labels: array<i32>;
@group(0) @binding(2) var<storage, read_write> out: array<f32>;

@compute @workgroup_size(1)
fn compute_confusion() {
    for (var k = 0u; k < 100u; k = k + 1u) {
        out[k] = 0.0;
    }
    let n = min(arrayLength(&labels), arrayLength(&logits) / 10u);
    for (var i = 0u; i < n; i = i + 1u) {
        let tc = labels[i];
        if (tc >= 0 && tc < 10) {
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
            let idx = u32(tc) * 10u + best_c;
            out[idx] = out[idx] + 1.0;
        }
    }
}
)wgsl";

bool has_view(const wire::Views& v, const std::string& name) {
    for (const auto& item : v.list) {
        if (item.name == name) return true;
    }
    return false;
}

}  // namespace
