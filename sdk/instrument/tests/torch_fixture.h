#pragma once
#include <doctest/doctest.h>
#include "../../../tests/support/gpu_skip.h"

#include <caliper/adapters/torch.hpp>
#include <caliper/adapters/exportable_pool.hpp>

#include <torch/torch.h>

#include <algorithm>
#include <atomic>
#include <thread>

using caliper::adapters::to_tensor;
using caliper::adapters::synced_to_tensor;
using caliper::adapters::stream_to_tensor;
