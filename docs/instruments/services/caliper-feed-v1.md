# caliper.feed.v1

Service id `caliper.feed.v1` streams live telemetry from the machine that runs Caliper App.
The app owns the telemetry providers and buffers their samples in a ring buffer for each channel. Each sample has a timestamp and a sequence number. The app offers a pull-based read surface. Any thread can call the service. Instruments copy samples into their own tensors on their job threads, so data still flows from tensors to pixels. The Caliper C++ view part callers reach the same surface through `caliper_core_get_service`.

The caller holds its own cursor. Thus the service needs no callbacks across Instrument ABI and keeps no state in the app for each reader.

## Types

<!-- c-api types sdk/instrument/include/caliper/services/feed_v1.h CaliperFeedSample CaliperFeedChannelInfo level=3 -->

## Calls

<!-- c-api calls sdk/instrument/include/caliper/services/feed_v1.h -->

## Ids

<!-- c-api ids sdk/instrument/include/caliper/services/feed_v1.h -->

## Semantics

A **channel** is one named f32 time series. It has an `id` such as `"sys.cpu.util"`, a display name, units and a nominal rate hint. A **sample** is `{ seq, t_ns, value, reserved0 }`. All channels share the same epoch, so a reader can align series on one timeline. With no provider or no channels, `caps()` returns `0` and every read yields nothing. The service never returns fake data. Enumerate the channels dynamically and never assume a fixed set, because other machines vend fewer channels or none.

### Honest-Loss Contract

Each channel keeps a fixed-capacity ring of 4096 samples, and an overflow drops the oldest sample. If a reader falls behind, its `seq` values jump. If the ring overwrites the sample after a nonzero cursor, the copy starts at the oldest available sample. Subtract `*cursor + 1` before the call from the first returned sequence number to count lost samples. A chart can show the jump as a gap counter. A stale channel with no new samples shows in its timestamps, and the service never interpolates.

### Thread Callability

Any thread can call the service. No call waits for a provider, the model, a file or the network. The only wait is for a lock that another thread holds while it finds, describes or adds one channel, adds one sample, or copies at most one ring. The reader then copies complete samples and advances its cursor to the last sample it copied.

Instrument job threads and embedder UI threads can read the same surface at the same time. The service has no instrument-registered or external sources, because every channel comes from a host provider.

## Providers

At host start, each platform provider registers the channels that it can read without extra privileges. The nominal rate is 10 Hz.

On Linux, the provider reads the aggregate CPU counters from `/proc/stat`. The `sys.cpu.util` percentage excludes idle time, I/O waits and time that the hypervisor takes from the guest. A sample needs two counter values. If a counter decreases or the total does not change, that interval has no CPU sample.

The `sys.mem.used` channel reports the percentage of host memory in use. The provider subtracts `MemAvailable` from `MemTotal` in `/proc/meminfo` and divides the result by `MemTotal`. Caliper App stops the sampler before it releases the store. A restart with the same store keeps the channel history.

On Linux, `sys.fan.rpm` reports fan speed in revolutions per minute. The provider selects the first readable `fanN_input` in path order under `/sys/class/hwmon`. It keeps this input until the next start. If the input fails or its optional `fanN_fault` flag does not read zero, the channel gets no sample. A stopped fan can report zero.

The Linux provider loads the NVIDIA Management Library from the installed driver at run time. It matches the display device by CUDA UUID. If the current device differs from the display selection, the provider omits the GPU channels. Without a current context, it requires a single visible CUDA device.

Each GPU counter has its own probe. The `sys.gpu.util` channel reports utilization in percent. The `sys.gpu.temp` channel reports GPU temperature in degrees Celsius, and `sys.gpu.power` reports power in watts. A missing library or unsupported counter gives no sample. A successful read of zero remains a sample.

The table lists the Linux and macOS sources for each channel. A dash means that the provider has no source for that channel.

<!-- BEGIN checked native_tables system channels -->
| Channel ID | Name | Units | Linux Source | macOS Source |
|---|---|---|---|---|
| `sys.cpu.util` | CPU Utilization | `%` | Differences in `/proc/stat` | Differences in `host_processor_info` |
| `sys.mem.used` | Memory Used | `%` | `/proc/meminfo` | `host_statistics64` |
| `sys.thermal.state` | Thermal State | none | — | `NSProcessInfo` |
| `sys.gpu.util` | GPU Utilization | `%` | NVIDIA Management Library | IOAccelerator performance statistics |
| `sys.gpu.temp` | GPU Temperature | `degC` | NVIDIA Management Library | — |
| `sys.gpu.power` | GPU Power | `W` | NVIDIA Management Library | — |
| `sys.fan.rpm` | Fan Speed | `rpm` | `/sys/class/hwmon` | AppleSMC in user space |
| `sys.temp.battery` | Battery Temperature | `degC` | — | AppleSMC in user space |
| `sys.power.battery` | Battery Power | `W` | — | IOPMPowerSource |
<!-- END checked native_tables system channels -->

On macOS, the memory channel reports used memory. It does not measure kernel pressure.
The macOS provider always registers the thermal channel. The reader labels the numeric values 0 through 3 as nominal, fair, serious and critical, respectively.
The other channels require a successful probe on the device.

Windows channels:

<!-- by hand: The provider builds its channel list inside the registration function in feed_provider_win.cpp. -->
| Channel id | Name | Units | Source |
|---|---|---|---|
| `sys.cpu.util` | CPU Utilization | `%` | `GetSystemTimes` deltas |
| `sys.mem.used` | Memory Used | `%` | `GlobalMemoryStatusEx` `dwMemoryLoad` |
| `sys.gpu.util` | GPU Utilization | `%` | NVML, loaded at runtime from the driver `nvml.dll`. Caliper App skips failed ticks, and the loss is visible. |
| `sys.gpu.temp` | GPU Temperature | `degC` | NVML |
| `sys.gpu.power` | GPU Power | `W` | NVML. After a device wakes, readings can exceed its power limit. The provider rejects readings above 1.5 times the reported nonzero limit |
| `sys.power.battery` | Battery Power | `W` | `CallNtPowerInformation`. Negative means discharging, as on macOS. Absent on desktops. |

Windows has no unprivileged path to CPU temperature or fan speed, so those channels do not exist there. The NVML channels exist only when an NVIDIA driver is present. The probe fails closed at start, and the app links no NVML library.

At startup the Windows provider registers channels that pass the probe. A restart can retain earlier registrations. The provider skips failed samples. A consumer displays whatever enumerates. On a host with no channels, it says so in one line and draws nothing.

## Instrument Process

The app samples each telemetry channel. A worker in the instrument host copies new samples at the provider cadence. Any instrument thread can read the local ring without a request to the app. Each sample keeps its original sequence number and timestamp. A slow reader can detect a gap with its cursor.
