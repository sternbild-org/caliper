// Provides shared LibTorch adapter imports for the instrument tests.
#pragma once
#include <caliper/adapters/torch.hpp>
#include <caliper/adapters/exportable_pool.hpp>

#include <torch/torch.h>

// The logging header of LibTorch defines CHECK as a macro that ends the program.
#undef CHECK
#include <doctest/doctest.h>
#include "../../../tests/support/gpu_skip.h"

#include <algorithm>
#include <atomic>
#include <thread>

using caliper::adapters::to_tensor;
using caliper::adapters::synced_to_tensor;
using caliper::adapters::stream_to_tensor;
