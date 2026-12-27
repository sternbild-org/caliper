# caliper.log.v1

Service id `caliper.log.v1` sends timestamped log lines from an instrument to Caliper App.

## Types

<!-- c-api types sdk/instrument/include/caliper/services/log_v1.h CaliperLogLevel level=0 -->

## Calls

<!-- c-api calls sdk/instrument/include/caliper/services/log_v1.h -->

## Ids

<!-- c-api ids sdk/instrument/include/caliper/services/log_v1.h -->

## Semantics

The service has these rules:

- **Pre-formatted lines.** Caliper App does not interpret a `printf` format string. Format the text in the instrument and pass the result.
- **Where it goes.** The `caliper` executable adds a local `HH:MM:SS` timestamp and the level tag to each line. It then writes the line to **stderr**. A program that embeds the core through the Caliper C++ view part can set `log_fn` in its `CaliperCoreDesc`. That program receives the instrument lines through the callback, tagged `[instrument] `, and nothing goes to stderr. See [Caliper C++ View Part Reference](../../cpp/embedding-api.md).
- **Threading.** Unlike `caliper.ui.v1`, `log()` can run on any thread the instrument owns, for example a background worker. The instrument must get the `CaliperLogV1*` table pointer with `get_service(CALIPER_LOG_V1)` during `initialize()` on the UI thread. It then caches the pointer and uses it from any thread.

## Instrument Process

Any instrument thread can queue a line for the app log. A worker sends queued lines to the app with their original severity. The app writes the manifest ID of the instrument before the text of each line, as in `[ai.caliperapp.hello-world] hello_world.on_init`. If the queue fills, the instrument process counts the dropped lines and sends a warning when it can.
