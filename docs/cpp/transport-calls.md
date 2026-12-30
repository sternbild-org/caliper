---
kind: reference
figure: none
---

# Session and Transport Calls

`caliper::Session` owns local shared-memory segments, WebSocket servers, upstream hub connections, views, scenes, run controls, and GPU program state. Free functions in `namespace caliper` operate on `caliper::default_session()`.

## Session Lifecycle

<!-- fragment: Use the `caliper` namespace and the declarations for `ConnectionEnd` and `std::optional`. Supply the omitted `Session` members and function definitions from Caliper C++. -->
```cpp
class Session {
public:
    Session();
    ~Session();
    Session(Session&&) noexcept;
    Session& operator=(Session&&) noexcept;
    void close();
    void abort();
    std::optional<ConnectionEnd> last_close() const;
};

Session& default_session();
void close();
void abort();
```

`Session` is move-only. Call `default_run()` to access the default run of the process. The earlier name `default_session()` returns the same object. Both `close()` and `abort()` end a pause, stop the pump and GPU programs, and close the local session. A call from the pump thread detaches that thread and does not wait for it.

Call `close()` to send queued data, BYE and the close frame in order. Call `abort()` from another thread to interrupt the wait. The destructor requests an abort with reason `shutdown` if the owner did not close the session.

After a connection ends, `last_close()` returns a `ConnectionEnd`. Before the first end it returns no value.

<!-- BEGIN checked interfaces fields ConnectionEnd -->
| Field | Type | Default | Content |
|---|---|---|---|
| `connection` | `uint64_t` | `0` | The connection number |
| `requested` | `std::optional<CloseRequest>` | `unset` | The `code` and `reason` of the first close that this session requested |
| `code` | `uint16_t` | `0` | The [close code](../reference/wire-protocol.md#close-codes) of the peer, or 1006 without a close frame |
| `reason` | `std::string` | `empty` | The reason in that frame, or the [cause](../development/owners-and-ends.md#connections) of the end |
| `initiated_here` | `bool` | `false` | This session started the close |
| `sent` | `bool` | `false` | The socket took all output through the close frame. A peer sends no receipt |
| `unsent_bytes` | `size_t` | `0` | The bytes that did not leave the queue |
<!-- END checked interfaces fields ConnectionEnd -->

## Local Shared Memory Calls

```cpp
void open_local(const LocalOptions& opts = {});
void close_local();

bool Session::local_open() const;
bool Session::local_attached() const;
std::string Session::local_session() const;
std::string Session::local_session_file() const;
std::string Session::local_data_dir() const;
```

`open_local()` opens a POSIX shared-memory live session on macOS and Linux. It throws `std::runtime_error` on other platforms. `close_local()` closes the local session and leaves any active WebSocket transport open. Use `local_attached()` to check the local heartbeat independently of network viewers. The Linux trainer uses this check in `--mode attach`.

The fields of `LocalOptions` control the local shared-memory session.

<!-- BEGIN checked interfaces fields LocalOptions -->
| Field | Type | Default | Purpose |
|---|---|---|---|
| `session` | `std::string` | `empty` | Explicit session token (auto-generated `clp-<pid>-<hex>` when empty). It has 1 to 20 characters of `A-Z`, `a-z`, `0-9`, `.`, `_` and `-`, and `open_local()` throws `std::invalid_argument` for another token. The call throws `std::runtime_error` while another producer in the same data folder has the session with this token |
| `script` | `std::string` | `empty` | Display name stored in the control header and session file |
| `data_dir` | `std::string` | `empty` | Root folder for the session files and the socket in `live/` (uses `CALIPER_DATA_DIR` or OS default when empty) |
| `write_session_file` | `bool` | `true` | Write the mode `0600` discovery file under `<data_dir>/live/`, which the session list shows |
<!-- END checked interfaces fields LocalOptions -->

With `write_session_file` set to `false`, the session does not appear in the session list, and a viewer attaches with its token. The lock file and the socket of the session still exist in `live/` while it is open, because the viewer connects to that socket.

## Direct Server Calls

```cpp
void serve(const ServeOptions& opts = {});

bool Session::serving() const;
uint16_t Session::port() const;
std::string Session::url() const;
std::string Session::stream_url() const;
std::string Session::token() const;
std::string Session::session_id() const;
int Session::attached() const;
```

`serve()` starts a loopback HTTP and WebSocket server on `127.0.0.1` that speaks Caliper Net wire protocol 3.2 at `/v3/stream`. `url()` returns `http://127.0.0.1:<port>/?token=<token>`, and `stream_url()` returns `ws://127.0.0.1:<port>/v3/stream?token=<token>`. Both return an empty string while the server does not listen. These links and `token()` give the [right to watch](stream-links.md#rights-of-a-link). `attached()` returns the sum of attached WebSocket viewers plus `1` if a local shared-memory viewer heartbeat is fresh.

The fields of `ServeOptions` control the direct server.

<!-- BEGIN checked interfaces fields ServeOptions -->
| Field | Type | Default | Purpose |
|---|---|---|---|
| `port` | `uint16_t` | `0` | Loopback TCP port (`0` selects an ephemeral port) |
| `token` | `std::string` | `empty` | Watch token (random 32-char hex string when empty) |
| `script` | `std::string` | `empty` | Script label sent in session identity (default `"caliper-cpp"`) |
| `session_id` | `std::string` | `empty` | Session identifier (auto-generated `clp-<pid>-<hex>` when empty) |
| `control` | `std::optional<bool>` | `unset` | Allow or refuse the changes of a client with the control token. Unset keeps the setting of the session, which allows them at the start |
| `programs` | `std::optional<bool>` | `unset` | Advertise or refuse GPU derive programs, also on the open connections. Unset keeps the setting of the session, which advertises them at the start |
| `max_connections` | `int` | `64` | Limit at viewer admission (`kDefaultMaxConnections`). This option applies only when `serve()` creates the sender |
| `series_retain` | `size_t` | `1048576` | Retained float history per series (`kSeriesNetworkRetain`, see the [series floor](network-streaming.md#security-and-limits)). This option applies only when `serve()` creates the sender |
| `assets_dir` | `std::string` | `empty` | Optional folder of static Caliper Web files served over HTTP. This option applies only when `serve()` creates the sender |
| `audio` | `std::optional<bool>` | `unset` | Enable or force off Wire 3.2 `audio` negotiation (reads `CALIPER_AUDIO` when unset) |
| `control_token` | `std::string` | `empty` | Control token (random 32-char hex string when empty) |
<!-- END checked interfaces fields ServeOptions -->

## Hub Connection Calls

```cpp
void connect(const std::string& hub_url, const ConnectOptions& opts = {});
void disconnect();

bool Session::connected() const;
bool Session::wait_connected(int timeout_ms = kDefaultWaitConnectedMs) const;
```

`connect()` waits for any previous upstream thread to exit, then starts a background WebSocket connection to a `caliper serve` hub. It converts `http://` to `ws://` and adds `/v3/stream` for an empty or root path. It appends a nonempty `opts.token` unless a query field starts with `token=`. It uses `?token=` for an empty query and `&token=` otherwise. It throws `std::invalid_argument` if `hub_url` lacks a scheme.

`connected()` reports whether the upstream session handshake is active. `wait_connected()` polls every 10 ms until `connected()` becomes `true` or `timeout_ms` expires. `disconnect()` closes the upstream link while any local `serve()` listener or local shared-memory session stays open.

The fields of `ConnectOptions` control the hub connection.

<!-- BEGIN checked interfaces fields ConnectOptions -->
| Field | Type | Default | Purpose |
|---|---|---|---|
| `token` | `std::string` | `empty` | Hub token for a URL without a literal `token=` field |
| `script` | `std::string` | `empty` | Script label announced to the hub |
| `session_id` | `std::string` | `empty` | Proposed session ID (hub appends `-2`, `-3` on live collision) |
| `control` | `std::optional<bool>` | `unset` | Accept or refuse run controls forwarded by a hub started with `--allow-control`. Unset keeps the setting of the session, which accepts them at the start |
| `programs` | `std::optional<bool>` | `unset` | Advertise or refuse GPU derive programs, also on the open connections. Unset keeps the setting of the session, which advertises them at the start |
| `series_retain` | `size_t` | `1048576` | Retained float history per series (`kSeriesNetworkRetain`, see the [series floor](network-streaming.md#security-and-limits)). This option applies only when `connect()` creates the sender |
| `audio` | `std::optional<bool>` | `unset` | Enable or force off Wire 3.2 `audio` negotiation (reads `CALIPER_AUDIO` when unset) |
<!-- END checked interfaces fields ConnectOptions -->
