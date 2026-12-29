// The connection pill reports the route and state of the producer.

#include "app/alive/connection_pill.h"
#include "core/platform/device_query.h"
#include <caliper/services/device_v1.h>

#include <doctest/doctest.h>

#include <initializer_list>
#include <string>

using namespace caliper_alive;

TEST_CASE("alive connection pill: starting state, GB10 live/reconnecting with host:port, and Mac Metal local") {
    // Endpoint host:port extractor strips scheme, path, query token, and userinfo.
    CHECK(extract_endpoint_host_port("ws://192.0.2.12:8765/live?token=secret") == "192.0.2.12:8765");
    CHECK(extract_endpoint_host_port("wss://spark.tailnet:8765/stream?t=1") == "spark.tailnet:8765");
    CHECK(extract_endpoint_host_port("http://127.0.0.1:8080/api") == "127.0.0.1:8080");
    CHECK(extract_endpoint_host_port("https://user:pass@host.example:443/v3") == "host.example:443");
    CHECK(extract_endpoint_host_port("[::1]:8765/live?token=abc") == "[::1]:8765");
    CHECK(extract_endpoint_host_port("192.0.2.12:8765") == "192.0.2.12:8765");

    // Local Mac starting never displays "offline".
    ConnectionInput mac_start;
    mac_start.device_name = "Apple M4 Max";
    mac_start.backend_name = "Metal";
    mac_start.is_local_managed_run = true;
    mac_start.producer_alive = false;
    mac_start.starting = true;
    mac_start.on_apple_host = true;
    auto pill = evaluate_connection_pill(mac_start);
    CHECK(pill.state == ConnectionRouteState::starting);
    CHECK(pill.route_short == "starting");
    CHECK(pill.text == "Mac \xC2\xB7 Metal \xC2\xB7 starting");

    ConnectionInput gb10;
    gb10.device_name = "NVIDIA GB10";
    gb10.backend_name = "CUDA";
    gb10.attached = true;
    gb10.is_network_stream = true;
    gb10.producer_alive = false;
    gb10.starting = true;
    gb10.endpoint = "ws://192.0.2.12:8765/stream?token=xyz";
    gb10.on_apple_host = false;
    pill = evaluate_connection_pill(gb10);
    CHECK(pill.state == ConnectionRouteState::starting);
    CHECK(pill.text == "GB10 \xC2\xB7 CUDA \xC2\xB7 starting");

    gb10.starting = false;
    gb10.producer_alive = true;
    pill = evaluate_connection_pill(gb10);
    CHECK(pill.state == ConnectionRouteState::live);
    CHECK(pill.text == "GB10 \xC2\xB7 CUDA \xC2\xB7 live");

    // Network drops while attached + pending -> keeps device & backend, tooltip shows host:port only.
    gb10.producer_alive = false;
    gb10.pending = true;
    pill = evaluate_connection_pill(gb10);
    CHECK(pill.state == ConnectionRouteState::reconnecting);
    CHECK(pill.text == "GB10 \xC2\xB7 CUDA \xC2\xB7 reconnecting\xE2\x80\xA6");
    CHECK(pill.tooltip == "Reconnecting to 192.0.2.12:8765");

    // Network ends cleanly -> ended.
    gb10.ended = true;
    pill = evaluate_connection_pill(gb10);
    CHECK(pill.state == ConnectionRouteState::ended);
    CHECK(pill.text == "GB10 \xC2\xB7 CUDA \xC2\xB7 ended");

    // Local Mac Metal via DeviceInfo adapter.
    caliper_host::DeviceInfo dev;
    dev.kind = CALIPER_DEV_METAL;
    dev.name = "Apple M4 Max";
    ConnectionInput local_lost = connection_from_host_device(dev, true, false, false, false, false, true);
    local_lost.lost = true;
    pill = evaluate_connection_pill(local_lost);
    CHECK(pill.state == ConnectionRouteState::ended);
    CHECK(pill.route_short == "lost");
    CHECK(pill.tooltip.find("local process lost") != std::string::npos);

    ConnectionInput local_in = connection_from_host_device(dev, true, false, true, true, false, false);
    local_in.on_apple_host = true;
    pill = evaluate_connection_pill(local_in);
    CHECK(pill.state == ConnectionRouteState::local);
    CHECK(pill.text == "Mac \xC2\xB7 Metal \xC2\xB7 local");

    // Dead producer with attached == true and pending == false must never display live/local teal;
    // when no endpoint is supplied, tooltip falls back cleanly to "Reconnecting".
    ConnectionInput net_dead;
    net_dead.device_name = "NVIDIA GB10";
    net_dead.backend_name = "CUDA";
    net_dead.attached = true;
    net_dead.is_network_stream = true;
    net_dead.producer_alive = false;
    net_dead.pending = false;
    net_dead.ended = false;
    net_dead.on_apple_host = false;
    pill = evaluate_connection_pill(net_dead);
    CHECK(pill.state == ConnectionRouteState::reconnecting);
    CHECK(pill.route_short == "reconnecting\xE2\x80\xA6");
    CHECK(pill.text == "GB10 \xC2\xB7 CUDA \xC2\xB7 reconnecting\xE2\x80\xA6");
    CHECK(pill.tooltip == "Reconnecting");

    ConnectionInput local_dead = local_in;
    local_dead.attached = true;
    local_dead.producer_alive = false;
    local_dead.pending = false;
    local_dead.ended = false;
    pill = evaluate_connection_pill(local_dead);
    CHECK(pill.state == ConnectionRouteState::disconnected);
    CHECK(pill.route_short == "offline");
    CHECK(pill.text == "Mac \xC2\xB7 Metal \xC2\xB7 offline");

    // Remote stream with unknown producer hardware omits device/backend without substituting
    // local viewer hardware or fabricating Remote / Stream / Host / CPU labels.
    auto check_remote_unknown_clean = [](const ConnectionPillModel& model) {
        CHECK(model.device_short.empty());
        CHECK(model.backend_short.empty());
        for (const std::string* field : {&model.text, &model.tooltip}) {
            CHECK(field->find("Mac") == std::string::npos);
            CHECK(field->find("Metal") == std::string::npos);
            CHECK(field->find("Host") == std::string::npos);
            CHECK(field->find("CPU") == std::string::npos);
            CHECK(field->find("Remote") == std::string::npos);
            CHECK(field->find("Stream") == std::string::npos);
            CHECK(field->find("token") == std::string::npos);
        }
    };

    ConnectionInput remote_unknown;
    remote_unknown.attached = true;
    remote_unknown.is_network_stream = true;
    remote_unknown.is_local_managed_run = false;
    remote_unknown.starting = true;
    remote_unknown.pending = true;
    remote_unknown.producer_alive = false;
    remote_unknown.endpoint = "ws://192.0.2.12:8765/v3/stream?token=secret_remote_tok";
    remote_unknown.on_apple_host = true;
    pill = evaluate_connection_pill(remote_unknown);
    CHECK(pill.state == ConnectionRouteState::starting);
    CHECK(pill.text == "starting");
    CHECK(pill.tooltip == "starting remote stream");
    check_remote_unknown_clean(pill);

    remote_unknown.starting = false;
    remote_unknown.pending = false;
    remote_unknown.producer_alive = true;
    pill = evaluate_connection_pill(remote_unknown);
    CHECK(pill.state == ConnectionRouteState::live);
    CHECK(pill.text == "live");
    CHECK(pill.tooltip == "remote live stream");
    check_remote_unknown_clean(pill);

    remote_unknown.producer_alive = false;
    remote_unknown.pending = true;
    pill = evaluate_connection_pill(remote_unknown);
    CHECK(pill.state == ConnectionRouteState::reconnecting);
    CHECK(pill.text == "reconnecting\xE2\x80\xA6");
    CHECK(pill.tooltip == "Reconnecting to 192.0.2.12:8765");
    check_remote_unknown_clean(pill);

    ConnectionInput remote_reconn_no_endpoint = remote_unknown;
    remote_reconn_no_endpoint.endpoint.clear();
    pill = evaluate_connection_pill(remote_reconn_no_endpoint);
    CHECK(pill.state == ConnectionRouteState::reconnecting);
    CHECK(pill.text == "reconnecting\xE2\x80\xA6");
    CHECK(pill.tooltip == "Reconnecting");
    check_remote_unknown_clean(pill);

    remote_unknown.pending = false;
    remote_unknown.ended = true;
    pill = evaluate_connection_pill(remote_unknown);
    CHECK(pill.state == ConnectionRouteState::ended);
    CHECK(pill.text == "ended");
    CHECK(pill.tooltip == "remote stream ended");
    check_remote_unknown_clean(pill);

    remote_unknown.problem = "closed by peer";
    pill = evaluate_connection_pill(remote_unknown);
    CHECK(pill.state == ConnectionRouteState::ended);
    CHECK(pill.text == "ended");
    CHECK(pill.tooltip == "remote stream ended: closed by peer");
    check_remote_unknown_clean(pill);

    remote_unknown.attached = false;
    remote_unknown.ended = false;
    remote_unknown.problem.clear();
    pill = evaluate_connection_pill(remote_unknown);
    CHECK(pill.state == ConnectionRouteState::disconnected);
    CHECK(pill.text == "offline");
    CHECK(pill.tooltip == "disconnected");
    check_remote_unknown_clean(pill);

    remote_unknown.problem = "connection refused";
    pill = evaluate_connection_pill(remote_unknown);
    CHECK(pill.state == ConnectionRouteState::disconnected);
    CHECK(pill.text == "offline");
    CHECK(pill.tooltip == "disconnected: connection refused");
    check_remote_unknown_clean(pill);

    ConnectionInput remote_unknown_non_apple = remote_unknown;
    remote_unknown_non_apple.on_apple_host = false;
    remote_unknown_non_apple.attached = true;
    remote_unknown_non_apple.producer_alive = true;
    remote_unknown_non_apple.problem.clear();
    pill = evaluate_connection_pill(remote_unknown_non_apple);
    CHECK(pill.state == ConnectionRouteState::live);
    CHECK(pill.text == "live");
    CHECK(pill.tooltip == "remote live stream");
    check_remote_unknown_clean(pill);
}
