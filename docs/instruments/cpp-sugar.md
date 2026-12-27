# C++ Sugar

`caliper.hpp` is the optional, header-only C++ layer in Caliper SDK over Instrument ABI. A C instrument can implement `abi.h` by hand. The C++ layer lets an author write a class and a macro instead of five `extern "C"` bridge functions and a hand-built descriptor. It requires **C++20**, because the `CALIPER_INSTRUMENT` macro uses designated initializers.

## `CALIPER_INSTRUMENT` Macro

You write a class that derives from `caliper::Instrument` and invoke the macro once:

```cpp
#include <caliper/caliper.hpp>

class MyInstrument final : public caliper::Instrument {
public:
    bool on_init(caliper::Host& host) override { host.log_info("hi"); return true; }
    void on_frame(const caliper::Frame& f) override { /* draw */ }
    void on_cleanup() override {}
};

CALIPER_INSTRUMENT(MyInstrument,
    .id       = "dev.example.myinstrument",
    .version  = "0.1.0",
    .name     = "My Instrument",
    .summary  = "one-line description",
    .tag      = "Demo",
    .services = {CALIPER_LOG_V1, CALIPER_UI_V1})
```

### Required Field Order

The fields are C++20 designated initializers on `caliper::InstrumentMeta`. **The order is fixed.** The compiler initializes the aggregate by position, so the names document the fields and do not allow reordering. The order is:

1. `.id`: the reverse-DNS identifier, which must match `caliper.toml`.
2. `.version`: the instrument semver, which must match the manifest.
3. `.name`: the human-facing title.
4. `.summary`: a one-line description.
5. `.tag`: a category label.
6. `.services`: a brace-list of required service-id macros, for example `{CALIPER_LOG_V1}`.

`.services` is a `const char*[15]`. The compiler initializes unused slots to null. Leave one slot for the required null terminator. Fifteen slots is the fixed capacity. List only the services that your instrument requires. Negotiation refuses to load an instrument when the app cannot vend a required service.

### Generated Code

The macro generates these items:

- One `static const caliper::InstrumentMeta kMeta` that holds the six fields.
- A `Holder` struct that pairs your class instance with a `caliper::Host`.
- Five static C++ bridge functions for creation, destruction, initialization, frames and cleanup. The descriptor export has C linkage.
- The single exported symbol `caliper_instrument_descriptor()`, which returns a `static const CaliperInstrumentDescriptor` wired to `kMeta` and the five bridges.

The bridges catch exceptions from `on_init`, `on_frame` and `on_cleanup`. They call `host.log_error`, which sends the message if the log service is available. The creation and destruction functions catch exceptions without that log call. `create` returns `nullptr` when `new` fails. The `initialize` bridge calls `caliper::ui::connect(host)` before `on_init`. The connection requires the UI service.

### One Macro per Library

The macro defines the `caliper_instrument_gen` namespace and the exported `caliper_instrument_descriptor` symbol. Thus **one shared library can contain exactly one `CALIPER_INSTRUMENT`**, because Instrument ABI allows one instrument per dylib. If a test binary must exercise several behaviors, keep one `CALIPER_INSTRUMENT` and switch the behavior from inside the class.

## `ui::connect` Semantics

`caliper::ui::connect(const CaliperHost*)` hands the ImGui context and allocator to the instrument, as [`caliper.ui.v1`](services/caliper-ui-v1.md) describes. It uses the one order that authors get wrong when they do the handoff by hand:

1. It fetches `caliper.ui.v1` with `get_service`. If Caliper App does not vend the service (a headless host), `connect` returns `false` and does nothing. Thus headless drivers work without a GL context.
2. It installs the allocator pair of Caliper App with `ImGui::SetAllocatorFunctions`. Every allocation in the instrument copy of ImGui then lands on the **app** heap, which makes context sharing across a library boundary sound.
3. It calls `ImGui::SetCurrentContext`, `ImPlot::SetCurrentContext` and `ImPlot3D::SetCurrentContext` with the host-owned contexts.

The macro calls `connect` inside `initialize`, so most instruments never call it directly.

## Service Wrappers

`caliper::Host` wraps the raw `CaliperHost`. `service(id)` calls `get_service`, `data_dir()` returns the data folder of the instrument, and `log_info` and `log_error` write through `caliper.log.v1`. The header provides typed wrappers for several services. Most wrappers take a `Host` and evaluate to `false` if the service is absent. The device and UI helpers use separate calls. A missing service can give an empty result. For example, `Device::query` returns a CPU record if the device service is absent. No wrapper exists for `caliper.feed.v1`, so call that table through `Host::service`.

<!-- BEGIN checked interfaces wrappers -->
| Wrapper | Service | Operations |
|---|---|---|
| `Jobs` | `caliper.jobs.v1` | [`submit`](services/caliper-jobs-v1.md), `request_cancel`, `is_running` and `progress_of` for background jobs. |
| `Metrics` | `caliper.metrics.v1` | [`begin_run`](services/caliper-metrics-v1.md), `end_run`, `scalar`, `histogram`, `image` and `hparams_json`. It does not wrap the `v1_1` query call. |
| `Artifacts` | `caliper.artifacts.v1` | [`put`](services/caliper-artifacts-v1.md) returns the digest as a `std::string` (empty on failure), plus `path_of` and `exists`. |
| `Data` | `caliper.data.v1` | [`query`](services/caliper-data-v1.md), `register_dataset`, `open_dataset` and `last_error`, plus the static helper `drain_numeric`, which reads an all-numeric Arrow stream into column-major doubles. |
| `Bridge` | `caliper.tensor_bridge.v1` | [Texture creation and update](services/caliper-tensor-bridge-v1.md), `alloc_shared` and `free_shared`, `caps()` from `v1_1`, and the imported-allocation calls from `v1_2`. `imtex` casts a texture id to an `ImTextureID`. Frame thread only. |
<!-- END checked interfaces wrappers -->

`Device::query(host)` reads [`caliper.device.v1`](services/caliper-device-v1.md) and returns a plain `Device` struct with `kind`, `index`, `name` and `free_memory_hint`. It reports the CPU when the service is absent.

[Hello World](hello-world.md) uses `Host` logging, and [MNIST Example](mnist-example.md) uses `Jobs`, `Device`, `Metrics`, and `Bridge`.

## Fixture-Host TDD Recipe

`caliper::testing::FixtureHost` (header `<caliper/fixture_host.h>`, target `caliper::sdk_testing`) is a headless fake `CaliperHost` for tests. By default, it vends `caliper.log.v1` and a `caliper.ui.v1_1` table with null contexts for dock hints, and `provide()` injects extra service tables. Because `get_service` returns `NULL` for `caliper.ui.v1` and other unprovided services, `ui::connect` does nothing. It records each logged line for `log_lines()` and `log_contains()`, and each dock hint for `dock_hints()` and `dock_role()`.

Instrument ABI has no user-data pointer, so the thunks use one static active pointer. Only one `FixtureHost` may be live in a process. Build one for each `TEST_CASE`, because the destructor clears the slot.

To drive an instrument, call `caliper_instrument_descriptor()`, then `api.create()`, `api.initialize(self, fx.host())`, `api.frame(self, &fi)` with a `CaliperFrameInfo` (set `struct_size`, `fb_width`, `fb_height`, `dpi_scale`), `api.cleanup(self)` and `api.destroy(self)`. Check the log with `fx.log_contains("hi")`.

```cpp
#include <doctest/doctest.h>
#include <caliper/caliper.hpp>
#include <caliper/fixture_host.h>

TEST_CASE("instrument: initialize logs and frame is exception-safe") {
    caliper::testing::FixtureHost fx;
    const CaliperInstrumentDescriptor* d = caliper_instrument_descriptor();

    void* self = d->api.create();
    REQUIRE(self != nullptr);
    REQUIRE(d->api.initialize(self, fx.host()));   // runs on_init
    CHECK(fx.log_contains("hi"));

    CaliperFrameInfo fi{};
    fi.struct_size = sizeof fi;
    fi.fb_width = 640; fi.fb_height = 480; fi.dpi_scale = 2.0f;
    d->api.frame(self, &fi);                        // runs on_frame

    d->api.cleanup(self);
    d->api.destroy(self);
}
```

## Full Source

```cpp
--8<-- "sdk/instrument/include/caliper/caliper.hpp"
```
