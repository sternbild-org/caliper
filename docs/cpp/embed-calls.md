---
kind: reference
figure: none
---

# Embed Component Calls

`<caliper/embed.hpp>` defines the C++17 RAII layer in `namespace caliper::embed` for the `Caliper::Embed` CMake target. It wraps `caliper/embed.h`, `caliper/live.h`, and `caliper/live_views.h` alongside `<caliper/caliper.hpp>` ([Caliper C++ View Part Reference](embedding-api.md)).

## Free Helpers and `RgbaImage`

```cpp
uint32_t api_version() noexcept;
bool colormap_lut(int32_t colormap, std::array<uint32_t, 256>& out) noexcept;
std::vector<uint8_t> encode_png(const uint8_t* rgba, int width, int height, int stride_bytes = 0);
bool write_png(const std::string& path, const uint8_t* rgba, int width, int height,
               int stride_bytes = 0);
```

`api_version()`, `colormap_lut()`, `encode_png()`, `write_png()`, and `RgbaImage::save_png()` run on any thread without a live `Core`. `encode_png()` and `write_png()` encode tightly packed or strided 8-bit RGBA pixels into standard PNG bytes with zero external libraries.

The header `<caliper/rgba_image.hpp>` defines `RgbaImage`. The header `<caliper/embed.hpp>` includes it.

`RgbaImage` stores `int width`, `int height`, and `std::vector<uint8_t> pixels`, with helpers `empty()`, `stride_bytes()`, `pixel_count()`, `data()`, and `save_png(const std::string& path)`.

## Option Structs

The optional name in `cmap` overrides `colormap`. A colon after a struct name identifies its base. The table lists inherited fields under the base.

<!-- BEGIN generated cpp_headers fields embed -->
| Struct | Field | Type | Default |
|---|---|---|---|
| CoreOptions | `renderer` | `CaliperRenderer` | `CALIPER_RENDERER_DEFAULT` |
|  | `data_dir` | `std::string` | `empty` |
|  | `instruments_dir` | `std::string` | `empty` |
|  | `on_log` | `std::function<void(int, const char*)>` | `empty` |
|  | `on_crash` | `std::function<void(const char*, const char*)>` | `empty` |
| EmbedViewOptions | `colormap` | `int32_t` | `static_cast<int32_t>(caliper::Colormap::Viridis)` |
|  | `cmap` | `std::string` | `empty` |
|  | `vmin` | `float` | `0.0f` |
|  | `vmax` | `float` | `1.0f` |
|  | `raw` | `bool` | `false` |
|  | `wait_gpu` | `bool` | `false` |
| LiveApplyOptions | `colormap` | `int32_t` | `static_cast<int32_t>(caliper::Colormap::Viridis)` |
|  | `cmap` | `std::string` | `empty` |
|  | `vmin` | `std::optional<float>` | `unset` |
|  | `vmax` | `std::optional<float>` | `unset` |
|  | `raw` | `bool` | `false` |
|  | `wait_gpu` | `bool` | `false` |
|  | `stamp_relative` | `bool` | `false` |
|  | `seq` | `uint64_t` | `0` |
|  | `stamp_ns` | `uint64_t` | `0` |
|  | `step` | `std::optional<int64_t>` | `unset` |
|  | `stats` | `std::vector<float>` | `empty` |
| LivePointsOptions : LiveApplyOptions | `points_dims` | `int32_t` | `3` |
|  | `label_count` | `int32_t` | `0` |
<!-- END generated cpp_headers fields embed -->

## `Core` Lifecycle and Canvas

`Core` is move-only RAII over `CaliperCore*`. One process holds at most one live `Core` at a time.

```cpp
explicit Core(const CoreOptions& opts = {});               // throws std::runtime_error on failure
static std::optional<Core> try_create(const CoreOptions& opts = {});
void shutdown() noexcept;
explicit operator bool() const noexcept;
bool valid() const noexcept;
CaliperCore* raw() noexcept;
const CaliperCore* raw() const noexcept;

bool attach_window(void* native_view, int width, int height, float content_scale = 1.0f);
bool attach_offscreen(int width, int height, float content_scale = 1.0f);
bool canvas_attached() const noexcept;
bool is_offscreen() const noexcept;
int canvas_width() const noexcept;
int canvas_height() const noexcept;
float content_scale() const noexcept;
```

## Frames, Input, Instruments, and Services

```cpp
void frame();
void pump_frames(int count);
void event(CaliperInputEvent ev);
void resize(int width, int height, float scale = 0.0f);
void mouse_move(float x, float y);
void mouse_button(int button, bool down, float x, float y);
void mouse_scroll(float dx, float dy);
void key(int key_code, bool down, uint32_t mods = 0);
void text(uint32_t codepoint);
void focus(bool focused);

bool load_instrument(const std::string& id);
void unload_instrument();
const void* get_service(const std::string& id) const;
std::string last_error() const;
```

When a live stream attaches, `frame()` calls `caliper_core_live_poll()` automatically before `caliper_core_frame()`. One record on the core holds refusals from both the C++ wrapper and the core, because the wrapper records its refusals with `caliper_core_set_error()`. `last_error()` returns that record directly from `caliper_core_last_error()`. A call that succeeds does not clear the text, and only the next refusal replaces it. A host reads `last_error()` after a call reports a failure. When the object has no core after `shutdown()` or a move, `last_error()` returns constant text that names that state.

## Live Stream Attachment

```cpp
bool attach_session(const std::string& session_name, const std::string& data_root = "");
bool attach_pid(int32_t pid, const std::string& data_root = "");
bool attach_url(const std::string& url);
bool attach(const caliper::Session& session);
void detach();
int poll();
bool live_attached() const noexcept;
CaliperLiveStatus live_status(bool reset_window = false);
```

`attach(session)` attaches to the stream of `session` with the right to control when `session.serving()` is `true`, or to `session.local_session()` when `session.local_open()` is `true`. It returns `false` with `last_error()` set if neither route is open. `data_root` is the data folder of the session, or empty for the default one. Live stream attachment runs on macOS and returns `false` on Windows.

## Direct Views, Readback, and PNG Export

```cpp
bool view_tensor(const std::string& name, const caliper::TensorView& tensor,
                 const EmbedViewOptions& opts = {});
bool show_heatmap(const std::string& name, const caliper::TensorView& tensor_2d,
                  const LiveApplyOptions& opts = {});
bool show_image(const std::string& name, const caliper::TensorView& rgba_u8,
                const LiveApplyOptions& opts = {});
bool show_points(const std::string& name, const caliper::TensorView& xyz,
                 const std::optional<caliper::TensorView>& aux = std::nullopt,
                 const LivePointsOptions& opts = {});
bool show_series(const std::string& name, const caliper::TensorView& values_1d,
                 uint64_t series_total = 0, const LiveApplyOptions& opts = {});
bool show_histogram(const std::string& name, const caliper::TensorView& bins_1d,
                    float lo, float hi, const LiveApplyOptions& opts = {});

RgbaImage read_pixels() const;
bool render_png(const std::string& path, int settle_frames = 3);
std::optional<CaliperViewInfo> view_info(const std::string& name) const;
RgbaImage view_readback(const std::string& name) const;
std::optional<CaliperLiveViewInfo> live_view_info(const std::string& name) const;
RgbaImage live_view_readback(const std::string& name) const;
std::vector<float> live_view_values(const std::string& name) const;
bool live_view_read_done(const std::string& name) const;
void set_paused(bool paused_state);
bool paused() const;
bool remove_view(const std::string& name);
bool remove_live_view(const std::string& name);
int view_count() const;
int live_view_count() const;
```

`show_points()` pads contiguous CPU `(N, 2)` float tensors to `(N, 3)` automatically. `render_png()` pumps `settle_frames` frames, calls `read_pixels()`, and writes the PNG file in one call.
