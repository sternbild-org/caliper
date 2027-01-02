---
kind: procedure
---

# Tensor Views

A C++17 program publishes live heatmaps, RGBA images, scalar curves, 2-D and 3-D point clouds, histograms, and audio. Caliper C++ accepts CPU, Metal, or CUDA tensors. Configure your target first through [CMake Setup](cmake-setup.md). For full option fields, see [View and Data Calls](view-calls.md).

## Heatmaps and Named Dimensions

Include `<caliper/caliper.hpp>`, open a transport, and pass a `caliper::TensorView` to `caliper::show()`. Set `ShowOptions::dims` and `data_view_json` to lay out a 3-D filter bank as one tiled mosaic:

<!-- fragment: Put the filter bank statements in a function. Keep the transport open for live publication. -->
```cpp
#include <caliper/caliper.hpp>
#include <vector>

caliper::serve();

std::vector<float> filters(32 * 3 * 3, 0.25f);
auto tv = caliper::TensorView::from_vector(filters, {32, 3, 3});

caliper::ShowOptions opts;
opts.cmap = "rdbu";
opts.dims = {"filter", "height", "width"};
opts.data_view_json = R"({"tile":"filter"})";

caliper::show(tv, "conv1.filters", opts);
```

When `ShowOptions::dims` is empty or has `rank - 1` names, `show()` detects RGBA images from rank-3 or higher tensors of any `DType`. It selects `(..., H, W, 3|4)` for `U8`, or for other types when `shape[rank - 3]` is not `1`, `3`, or `4`. Otherwise, it selects `(..., 3|4, H, W)` when `shape[rank - 3]` is `3` or `4`. Full-rank `ShowOptions::dims` selects a heatmap. Set `ShowOptions::raw = true` to pass `CALIPER_NET_SNAP_RAW` and `CALIPER_LIVE_SNAP_RAW`. Viewers then draw the heatmap or image 1:1 at canvas origin `(0, 0)` with no window chrome for byte-exact tests.

## Scalar Series

Call `caliper::series()` to append scalar metrics such as loss or throughput. Pass a single `double`, a contiguous `const float*` batch, or a `TensorView`:

<!-- fragment: Include `<caliper/caliper.hpp>` and `<vector>`. Use a function with an open transport to publish the loss and accuracy series. -->
```cpp
double loss = 0.42;
caliper::series(loss, "loss");

std::vector<float> batch_metrics = {0.81f, 0.84f, 0.86f};
caliper::series(batch_metrics.data(), batch_metrics.size(), "accuracy");
```

On a network stream, each series retains up to `kSeriesNetworkRetain` recent floats by default. Set `ServeOptions::series_retain` or `ConnectOptions::series_retain` to change this limit. Caliper raises smaller values to the [protocol minimum](network-streaming.md#security-and-limits). A local ring in POSIX shared memory retains up to `kSeriesLocalCapacity` recent floats. See [Package Constants](caliper-cpp-api.md#package-constants) for both capacities. A late viewer receives the retained history of its transport before new updates arrive.

## Point Clouds

Call `caliper::points()` with an `(N, 2)` or `(N, 3)` coordinate tensor. Pass an optional second `TensorView` for scalar colormap values or integer class labels:

<!-- fragment: Include `<caliper/caliper.hpp>` and `<vector>`. Use a function with an open transport to publish the coordinates and class labels. -->
```cpp
std::vector<float> xyz(1000 * 3, 0.0f);
std::vector<int32_t> labels(1000, 0);

auto coords = caliper::TensorView::from_vector(xyz, {1000, 3});
auto cls = caliper::TensorView::from_vector(labels, {1000});

caliper::PointsOptions popts;
popts.classes = 10;
caliper::points(coords, cls, "embedding", popts);
```

When you omit `PointsOptions::classes`, the second tensor maps through `popts.cmap` as a continuous scalar attribute.

## Histograms

Call `caliper::histogram()` to bin values into equal-width buckets. Customize bucket count and explicit bounds through `HistogramOptions`:

<!-- fragment: Include `<caliper/caliper.hpp>` and `<vector>`. Use a function with an open transport to publish the weight histogram. -->
```cpp
std::vector<float> weights(4096, 0.1f);
auto wtv = caliper::TensorView::from_vector(weights, {64, 64});

caliper::HistogramOptions hopts;
hopts.bins = 64;
hopts.min = -1.0;
hopts.max = 1.0;

caliper::histogram(wtv, "fc1.weight.hist", hopts);
```

When `min` or `max` stays unset, Caliper computes finite bounds from the tensor values automatically.

## Metal Buffers and Grouped Offers

Wrap a Metal buffer without a host copy through `TensorView::from_metal()`. Attach an optional `to_cpu` callback for calls that read host memory. Call `caliper::publish()` to register the buffer for GPU programs as `live:<name>` without a host copy:

<!-- fragment: Use a function with the Caliper C++ header. Supply the Metal buffer pointer, its byte offset, its owner and a callback that copies the buffer to CPU memory. -->
```cpp
auto mtl_view = caliper::TensorView::from_metal(
    mtl_buf_ptr,
    byte_offset,
    caliper::DType::F32,
    {128, 128},
    {},
    owner_ptr,
    [&]() { return stage_buffer_to_cpu(); }
);
caliper::publish("layer1.act", mtl_view);
```

When a program holds many layers, register one grouped view with `caliper::offer()` and refresh individual sources with `Session::update_source()`. Unselected sources perform zero copy work.

## Rate Limits and Shutdown

New heatmaps, images, point clouds and histograms default to `kDefaultRateHz` (`60.0` Hz). Audio and local series publication default to `0.0`. Set `rate_hz = 0.0` to snapshot on every call when a slot is free. Set a lower frequency to reduce CPU and socket work. Call `caliper::close()` before program exit to stop background threads and remove local session files cleanly.
