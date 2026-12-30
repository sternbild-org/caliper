# Caliper C++ Reference

Caliper C++ provides two C++17 CMake targets (`Caliper::Caliper` and `Caliper::Embed`) plus the installable `caliper-embed` C view library (`caliper::embed`). `Caliper::Caliper` exposes `<caliper/caliper.hpp>`, `<caliper/torch.hpp>`, and `<caliper/live_net.h>` for headless export, run control, and model watch. `Caliper::Embed` adds `<caliper/embed.hpp>` for in-process window and offscreen views. See [CMake Setup](cmake-setup.md) and [Package Linking](linking.md) for build and link steps.

The reference pages cover every public call and option struct:

- [View and Data Calls](view-calls.md): `show`, `points`, `series`, `histogram`, `audio`, `offer`, `update_source`, `set_data_view`, and `publish`.
- [Session and Transport Calls](transport-calls.md): `Session`, `default_session`, `open_local`, `serve`, `connect`, and status queries.
- [Run Control Calls](run-control-calls.md): `step`, `pause`, `resume`, `param`, `action`, `items`, and handle classes.
- [Scene Calls](scene-calls.md): `Scene` geometry batches, cameras, transforms, class tables, and clears.
- [LibTorch Adapter Calls](torch-calls.md): `from_torch`, `torch::Tensor` overloads, `watch`, `WatchOptions`, and `WatchHandle`.
- [Embed Component Calls](embed-calls.md): `caliper::embed::Core`, `RgbaImage`, option structs, and standalone PNG helpers.
- [Caliper C++ View Part Reference](embedding-api.md): Complete C function, type, constant, and version contract for `caliper/embed.h`, `caliper/live.h`, and `caliper/live_views.h`.

## Package Constants

The first table lists the series and default constants from `namespace caliper` in `<caliper/caliper.hpp>`.

<!-- BEGIN checked interfaces constants -->
| Constant | Value | Purpose |
|---|---|---|
| `kSeriesLocalCapacity` | `4096` | Ring capacity in floats for one local shared-memory series |
| `kSeriesNetworkRetain` | `size_t(1) << 20` | Default retained float history per series on network streams |
| `kDefaultRateHz` | `60.0` | Default per-view snapshot rate limit in Hz |
| `kDefaultMaxConnections` | `64` | Default concurrent WebSocket limit for `serve()` |
| `kDefaultHistogramBins` | `64` | Default bucket count for `histogram()` |
| `kDefaultWaitConnectedMs` | `10000` | Default timeout in milliseconds for `Session::wait_connected()` |
<!-- END checked interfaces constants -->

The second table lists the audio limits and the maximum name length from `namespace caliper` in `<caliper/caliper.hpp>`.

<!-- BEGIN generated interfaces constants kAudio kViewName -->
| Constant | Value |
|---|---|
| `kAudioMinSampleRateHz` | `8000` |
| `kAudioMaxSampleRateHz` | `192000` |
| `kAudioMaxChannels` | `2` |
| `kAudioMaxFrames` | `16760832` |
| `kAudioMaxBytes` | `67043328` |
| `kViewNameMaxBytes` | `63` |
<!-- END generated interfaces constants kAudio kViewName -->

## Element Types and Devices

`DType` names the supported scalar formats, and `Device` tags host or accelerator storage:

<!-- fragment: Use the `caliper` namespace and supply the standard declarations for `uint8_t` and `size_t`. Link the Caliper C++ definitions. -->
```cpp
enum class DType : uint8_t { F32, F16, BF16, I64, I32, U8, U16, U32 };
size_t dtype_size(DType dt) noexcept;
const char* dtype_name(DType dt) noexcept;

enum class DeviceType : uint8_t { CPU, CUDA, Metal };
struct Device {
    DeviceType type = DeviceType::CPU;
    int index = 0;
    static Device cpu() noexcept;
    static Device metal(int idx = 0) noexcept;
    static Device cuda(int idx = 0) noexcept;
    bool is_cpu() const noexcept;
    bool is_metal() const noexcept;
    bool is_cuda() const noexcept;
};
```

`dtype_size()` returns the byte width of one element, and `dtype_name()` returns the wire string (`"f32"`, `"f16"`, `"bf16"`, `"i64"`, `"i32"`, `"u8"`, `"u16"`, or `"u32"`).

`DeviceType` uses the values of `CaliperDeviceKind` in Caliper SDK. Rebuild C++ clients and libraries together because tensor views pass this byte between them. Caliper Net does not transmit this byte.

## Tensor View Type

`caliper::TensorView` describes any host or GPU tensor without a copy:

<!-- BEGIN checked interfaces members TensorView -->
| Member | Type | Purpose |
|---|---|---|
| `data` | `const void*` | Host pointer for CPU tensors |
| `native_handle` | `void*` | Native device handle such as `id<MTLBuffer>` or CUDA pointer |
| `byte_offset` | `uint64_t` | Byte offset into `data` or `native_handle` |
| `dtype` | `DType` | Element scalar type (default `DType::F32`) |
| `shape` | `std::vector<int64_t>` | Dimension sizes in elements |
| `strides` | `std::vector<int64_t>` | Strides in elements (empty denotes C-contiguous layout) |
| `device` | `Device` | Storage device (default `Device::cpu()`) |
| `owner` | `std::shared_ptr<const void>` | Optional shared owner that keeps tensor memory alive |
| `to_cpu` | `std::function<TensorView()>` | Optional lazy CPU copy callback for device tensors |
<!-- END checked interfaces members TensorView -->

Helper methods include `numel()`, `nbytes()`, `empty()`, `ndim()`, and `is_contiguous()`. Three static factories build common views:

<!-- fragment: Include the Caliper C++ header. In a C++ function, supply `ptr`, `mtl_buffer`, `byte_offset`, `dt`, `shape` and `vec`. Pass optional values without the parameter names. -->
```cpp
TensorView::from_cpu(ptr, dt, shape, strides = {}, owner = {});
TensorView::from_metal(mtl_buffer, byte_offset, dt, shape, strides = {}, owner = {}, to_cpu = {});
TensorView::from_vector(vec, shape = {});  // float, int32_t, or uint8_t
```

## Colormaps and View Kinds

`Colormap` enumerates 16 palettes (`0` to `15`). The first eight are `Viridis`, `Magma`, `RdBu`, `Greys`, `Cividis`, `Inferno`, `Plasma`, and `Turbo`. The next eight are `Twilight`, `Coolwarm`, `Batlow`, `Vik`, `Roma`, `Oslo`, `Lajolla`, and `Berlin`. `colormap_index(const std::string& name)` maps case-insensitive palette names to their integer index and throws `std::invalid_argument` on unknown names.

`ViewKind` defines `Heatmap` (`1`), `Image` (`2`), `Points` (`3`), `Series` (`4`), `Histogram` (`5`), `Scene` (`6`), and `Audio` (`9`). `Session::offer()` rejects `Audio` and requires `Session::audio()` for audio streams.

## Thread Rules

The session and its handles use locks for shared state. Finish calls on an object before you move or destroy it. Call `Session::step()` from your worker thread. Actions and pause waits then stay aligned with loop iterations.

Viewer selections call `ItemSpaceOptions::on_select` on the network pump thread. The `select()` and `clear()` methods call it on the caller's thread. A helper thread runs `details_json`.

`caliper::embed::Core` follows the Caliper C++ view part C thread contract ([Threading](embedding-api.md#threading)). Call every `Core` member on one frame thread. The free functions `caliper::embed::api_version()` and `caliper::embed::colormap_lut()` run on any thread. Any-thread service tables from `get_service()` also run on any thread.
