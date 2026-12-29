// Caliper API v0 (api_server.h): the routes, the checks of a plain request,
// and the server around an embedded hub.
#include "app/api/api_server.h"

#include "protocol/caliper_codes.gen.h"
#include "compute/live/audio_gate.h"
#include "core/commands/former_names.gen.h"
#include "core/names_gen.h"
#include "protocol/base/sha256.h"
#include "protocol/net/control_gate.h"
#include "protocol/net/json.h"
#include "protocol/net/sha1.h"
#include "protocol/net/wire.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace caliper_api {

using caliper_net::ConnId;
using caliper_net::HttpRequest;

namespace {

const char kPrefix[] = "/" CALIPER_VERSION_HTTP_API_PREFIX "/";
const char kLaunchHead[] = "/" CALIPER_VERSION_HTTP_API_PREFIX "/instruments/";
const char kLaunchTail[] = "/launch";
const char kCommands[] = "/" CALIPER_VERSION_HTTP_API_PREFIX "/commands";
const char kCommandHead[] = "/" CALIPER_VERSION_HTTP_API_PREFIX "/commands/";
const char kApprovalHead[] = "/" CALIPER_VERSION_HTTP_API_PREFIX "/approvals/";

bool starts_with(const std::string& s, const char* p) {
    const size_t n = std::char_traits<char>::length(p);
    return s.size() >= n && s.compare(0, n, p) == 0;
}

bool ends_with(const std::string& s, const char* p) {
    const size_t n = std::char_traits<char>::length(p);
    return s.size() >= n && s.compare(s.size() - n, n, p) == 0;
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return s.substr(a, b - a);
}

// The part of a path after `head`, when it is 1 to 128 characters without a '/'.
bool tail_after(const std::string& path, const char* head, std::string* tail) {
    if (!starts_with(path, head)) return false;
    const size_t a = std::char_traits<char>::length(head);
    if (path.size() == a || path.size() - a > 128 || path.find('/', a) != std::string::npos) return false;
    *tail = path.substr(a);
    return true;
}

// The bytes of the blueprint asset `name` (one of kBlueprintAssets) in `dir`, at most
// kBlueprintAssetMaxBytes; false when it is missing, unreadable or larger.
constexpr std::streamoff kBlueprintAssetMaxBytes = std::streamoff(64) << 20;
bool read_blueprint_asset(const std::string& dir, const std::string& name, std::string* out) {
    if (!blueprint_asset(name)) return false;
    std::ifstream f(dir + "/" + name, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamoff n = f.tellg();
    if (n < 0 || n > kBlueprintAssetMaxBytes) return false;
    out->assign(static_cast<size_t>(n), '\0');
    f.seekg(0);
    return static_cast<bool>(f.read(out->data(), n));
}

// The content security policy of the blueprint page `html`. Its one inline script is the script of the build, and the
// policy names the hash of that script in the page that this server answers, thus no other inline script runs. VS Code
// does the same for its callback page (src/vs/server/node/webClientServer.ts, _getScriptCspHashes). A browser reads each
// CRLF of a page as LF before it computes the hash.
std::string page_policy(const std::string& html) {
    constexpr std::string_view kOpen = "<script type=\"module\">";
    std::string script_hash;
    if (const size_t open = html.find(kOpen); open != std::string::npos) {
        const size_t begin = open + kOpen.size();
        std::string script = html.substr(begin, html.find("</script>", begin) - begin);
        for (size_t at = 0; (at = script.find("\r\n", at)) != std::string::npos;) script.erase(at, 1);
        const std::string hex = caliper_host::sha256_hex(script.data(), script.size());
        std::string digest;
        for (size_t i = 0; i < hex.size(); i += 2) digest += static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16));
        script_hash = " 'sha256-" + caliper_net::base64_encode(digest.data(), digest.size()) + "'";
    }
    return "default-src 'none'; script-src 'self'" + script_hash + " 'wasm-unsafe-eval'; "
           "style-src 'unsafe-inline'; font-src data:; img-src data: blob:; connect-src 'self'; "
           "base-uri 'none'; form-action 'none'; frame-ancestors 'none'";
}

size_t header_count(const HttpRequest& r, const char* name) {
    size_t n = 0;
    for (const auto& h : r.headers)
        if (h.first == name) ++n;
    return n;
}

// ---- the shape of a JSON body, without building it ----------------------------------------
// A recursive descent over RFC 8259 that keeps nothing. The caller has checked
// that the text is UTF-8; depth stops at kMaxJsonDepth + 1.
struct ShapeReader {
    const char* p;
    const char* end;
    bool too_deep = false;

    void ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    }
    bool lit(const char* w) {
        const size_t n = std::char_traits<char>::length(w);
        if ((size_t)(end - p) < n || std::char_traits<char>::compare(p, w, n) != 0) return false;
        p += n;
        return true;
    }
    static int hex(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    // The four hex digits of a u escape, after the backslash and the 'u'; -1 when malformed.
    long u4() {
        if (end - p < 4) return -1;
        long v = 0;
        for (int i = 0; i < 4; ++i) {
            const int h = hex(p[i]);
            if (h < 0) return -1;
            v = v * 16 + h;
        }
        p += 4;
        return v;
    }
    bool string() {
        ++p;   // the opening quote
        while (p < end) {
            const unsigned char c = (unsigned char)*p++;
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') continue;
            if (p == end) return false;
            const char e = *p++;
            if (e == 'u') {
                const long v = u4();
                if (v < 0 || (v >= 0xDC00 && v <= 0xDFFF)) return false;
                if (v >= 0xD800 && v <= 0xDBFF) {
                    if (end - p < 2 || p[0] != '\\' || p[1] != 'u') return false;
                    p += 2;
                    const long lo = u4();
                    if (lo < 0xDC00 || lo > 0xDFFF) return false;
                }
            } else if (!std::strchr("\"\\/bfnrt", e) || e == 0) {
                return false;
            }
        }
        return false;
    }
    bool digits() {
        const char* s0 = p;
        while (p < end && *p >= '0' && *p <= '9') ++p;
        return p > s0;
    }
    bool number() {
        if (p < end && *p == '-') ++p;
        if (p < end && *p == '0') ++p;
        else if (!(p < end && *p >= '1' && *p <= '9') || !digits()) return false;
        if (p < end && *p == '.') {
            ++p;
            if (!digits()) return false;
        }
        if (p < end && (*p == 'e' || *p == 'E')) {
            ++p;
            if (p < end && (*p == '+' || *p == '-')) ++p;
            if (!digits()) return false;
        }
        return true;
    }
    bool value(int depth) {
        ws();
        if (p == end) return false;
        const char c = *p;
        if (c == '{' || c == '[') {
            if (depth + 1 > kMaxJsonDepth) {
                too_deep = true;
                return false;
            }
            const char close = c == '{' ? '}' : ']';
            ++p;
            ws();
            if (p < end && *p == close) {
                ++p;
                return true;
            }
            for (;;) {
                if (c == '{') {
                    ws();
                    if (p == end || *p != '"' || !string()) return false;
                    ws();
                    if (p == end || *p != ':') return false;
                    ++p;
                }
                if (!value(depth + 1)) return false;
                ws();
                if (p == end) return false;
                if (*p == close) {
                    ++p;
                    return true;
                }
                if (*p != ',') return false;
                ++p;
            }
        }
        if (c == '"') return string();
        if (c == 't') return lit("true");
        if (c == 'f') return lit("false");
        if (c == 'n') return lit("null");
        return number();
    }
};

}  // namespace

// ---- routing ------------------------------------------------------------------------------

Routed route(const std::string& method, const std::string& path) {
    Routed r;
    if (path == "/" CALIPER_VERSION_HTTP_API_PREFIX "/info") {
        r.route = Route::Info;
    } else if (path == "/" CALIPER_VERSION_HTTP_API_PREFIX "/instruments") {
        r.route = Route::Instruments;
    } else if (path == "/" CALIPER_VERSION_HTTP_API_PREFIX "/capture.png") {
        r.route = Route::Capture;
    } else if (path == kStreamPath || path == kStreamAlias) {
        r.route = Route::Stream;
    } else if (path == "/" CALIPER_VERSION_HTTP_API_PREFIX "/mcp/connection") {
        r.route = Route::McpConnection;
    } else if (path == kCommands) {
        r.route = Route::Commands;
    } else if (path == kBlueprintPagePath) {
        r.route = Route::BlueprintPage;
    } else if (path == kSessionPath) {
        r.route = Route::Session;
    } else if (path == kAudioPath) {
        r.route = Route::Audio;
    } else if (tail_after(path, kBlueprintAssetHead, &r.name) && blueprint_asset(r.name)) {
        r.route = Route::BlueprintAsset;
    } else if (tail_after(path, kCommandHead, &r.name)) {
        r.route = Route::Command;
        // Each check after the route knows one name per command.
        for (const auto& name : caliper_builder::generated::kFormerNames)
            if (r.name == name.former) r.name = name.name;
    } else if (tail_after(path, kApprovalHead, &r.name)) {
        r.route = Route::Approval;
    } else if (starts_with(path, kLaunchHead) && ends_with(path, kLaunchTail)) {
        const size_t a = sizeof kLaunchHead - 1;
        const size_t b = path.size() - (sizeof kLaunchTail - 1);
        if (b > a && path.find('/', a) == b) {
            r.route = Route::Launch;
            r.instrument_id = path.substr(a, b - a);
        }
    }
    if (r.route == Route::None) return r;
    if (r.route == Route::Session) {
        r.allow = "POST, DELETE";
        r.method_ok = method == "POST" || method == "DELETE";
        return r;
    }
    r.allow = r.route == Route::Launch || r.route == Route::Command ? "POST" : "GET";
    r.method_ok = method == r.allow;
    return r;
}

bool blueprint_asset(const std::string& name) {
    for (const char* n : kBlueprintAssets)
        if (name == n) return true;
    return false;
}

bool viewer_command(const std::string& name) {
    for (const char* n : kViewerCommands)
        if (name == n) return true;
    return false;
}

bool session_command(const std::string& name) {
    for (const char* n : kSessionCommands)
        if (name == n) return true;
    return false;
}

bool plausible_instrument_id(const std::string& id) {
    if (id.empty() || id.size() > 128) return false;
    int seg = 0;
    for (char c : id) {
        if (c == '.') {
            if (seg == 0) return false;
            seg = 0;
            continue;
        }
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok) return false;
        seg++;
    }
    return seg > 0;
}

bool plausible_approval_id(const std::string& id) {
    if (id.empty() || id.size() > 128) return false;
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
              c == '_' || c == ':' || c == '-'))
            return false;
    return true;
}

bool parse_audio_query(const std::string& raw_query, AudioQuery* out, std::string* err) {
    auto fail = [&](const std::string& msg) {
        if (err) *err = msg;
        return false;
    };
    if (raw_query.empty()) return fail("missing 'source' and 'step' query parameters");
    bool has_source = false;
    bool has_step = false;
    std::string source;
    int64_t step = 0;

    size_t pos = 0;
    while (pos <= raw_query.size()) {
        const size_t amp = raw_query.find('&', pos);
        const std::string pair = raw_query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        if (!pair.empty()) {
            const size_t eq = pair.find('=');
            const std::string raw_k = eq == std::string::npos ? pair : pair.substr(0, eq);
            const std::string raw_v = eq == std::string::npos ? std::string() : pair.substr(eq + 1);
            std::string k, v;
            if (!caliper_net::url_decode(raw_k, &k) || !caliper_net::url_decode(raw_v, &v))
                return fail("malformed percent-encoding in query");
            if (k == "source") {
                if (has_source) return fail("duplicate 'source' query parameter");
                if (v.empty()) return fail("'source' must not be empty");
                if (v.size() > CALIPER_NET_TENSOR_NAME_MAX)
                    return fail("'source' exceeds maximum length of 255 bytes");
                if (v.find('\0') != std::string::npos) return fail("'source' must not contain NUL");
                if (!caliper_net::valid_utf8(v.data(), v.size())) return fail("'source' must be valid UTF-8");
                source = std::move(v);
                has_source = true;
            } else if (k == "step") {
                if (has_step) return fail("duplicate 'step' query parameter");
                if (v.empty()) return fail("'step' must not be empty");
                uint64_t acc = 0;
                for (unsigned char ch : v) {
                    if (ch < '0' || ch > '9') return fail("'step' must be a non-negative integer");
                    const uint64_t d = static_cast<uint64_t>(ch - '0');
                    if (acc > (static_cast<uint64_t>(INT64_MAX) - d) / 10ull)
                        return fail("'step' exceeds INT64_MAX");
                    acc = acc * 10ull + d;
                }
                step = static_cast<int64_t>(acc);
                has_step = true;
            }
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    if (!has_source) return fail("missing 'source' query parameter");
    if (!has_step) return fail("missing 'step' query parameter");
    if (out) {
        out->source = std::move(source);
        out->step = step;
    }
    return true;
}

bool token_ok(const HttpRequest& r, const std::string& token, bool query_ok) {
    if (token.empty()) return false;
    bool has_header = false;
    for (const auto& h : r.headers)
        if (h.first == "authorization") has_header = true;
    if (has_header) {
        // "Bearer <token>", the scheme in any case. Only the first header counts.
        const std::string v = trim(r.header("authorization"));
        const size_t sp = v.find_first_of(" \t");
        if (sp == std::string::npos || lower(v.substr(0, sp)) != "bearer") return false;
        return caliper_net::wire::token_equal(trim(v.substr(sp + 1)), token);
    }
    std::string q;
    if (!query_ok || !r.query_param(CALIPER_NET_TOKEN_PARAM, &q)) return false;
    return caliper_net::wire::token_equal(q, token);
}

std::string TokenTable::find(const HttpRequest& r, bool query_ok, std::string* client, std::string* turn,
                             std::shared_ptr<const std::atomic<bool>>* open, bool* from_query,
                             std::string* presented_out, std::string* connection) const {
    if (open) open->reset();
    if (connection) connection->clear();
    if (client) client->clear();
    if (turn) turn->clear();
    if (from_query) *from_query = false;
    if (presented_out) presented_out->clear();
    // The token the request presents: the first Authorization header's
    // "Bearer <token>", else, when query_ok, the query parameter.
    std::string presented;
    bool has_header = false;
    for (const auto& h : r.headers)
        if (h.first == "authorization") has_header = true;
    if (has_header) {
        const std::string v = trim(r.header("authorization"));
        const size_t sp = v.find_first_of(" \t");
        if (sp == std::string::npos || lower(v.substr(0, sp)) != "bearer") return {};
        presented = trim(v.substr(sp + 1));
    } else if (!query_ok || !r.query_param(CALIPER_NET_TOKEN_PARAM, &presented)) {
        return {};
    } else if (from_query) {
        *from_query = true;
    }
    if (presented.empty()) return {};
    // Every entry is compared, in constant time each, whichever matches.
    std::string origin;
    for (const auto& entry : entries) {
        if (!entry.token.empty() && caliper_net::wire::token_equal(presented, entry.token) && origin.empty()) {
            origin = entry.origin;
            if (client) *client = entry.client;
            if (turn) *turn = entry.turn;
            if (open) *open = entry.open;
            if (connection) *connection = entry.connection;
        }
    }
    if (presented_out && !origin.empty()) *presented_out = presented;
    return origin;
}

Verdict check(const HttpRequest& r, const std::string& token, bool command_layer, const std::string& viewer_token) {
    TokenTable t;
    t.entries.push_back({token, "api"});
    if (!viewer_token.empty()) t.entries.push_back({viewer_token, "viewer"});
    return check(r, t, command_layer);
}

namespace {

// An Origin header that names this server itself: the page it serves.
bool own_origin(const std::string& origin, uint16_t port) {
    if (port == 0) return false;
    const std::string p = ":" + std::to_string(port);
    return origin == "http://127.0.0.1" + p || origin == "http://localhost" + p;
}

// Reads the headers of the person's interface context into `v` (THE COMMAND
// LAYER). False with a 400 in `v` when a token other than the browser
// session's sends one, when one is repeated, or when a value does not decode.
bool control_context(const HttpRequest& r, bool person_window, Verdict* v) {
    for (const char* h : {kSourcePanelHeader, kParameterDragHeader, kControlAttachmentHeader}) {
        const size_t n = header_count(r, h);
        if (n == 0 || (person_window && n == 1)) continue;
        v->status = 400;
        v->message = person_window ? std::string("Send the ") + h + " header only once."
                                   : std::string("The ") + h + " header requires a browser access token.";
        return false;
    }
    std::string panel, attachment;
    if (header_count(r, kSourcePanelHeader) && !caliper_net::url_decode(r.header(kSourcePanelHeader), &panel)) {
        v->status = 400;
        v->message = "Use percent encoding for the x-caliper-source-panel header.";
        return false;
    }
    if (header_count(r, kControlAttachmentHeader) && !caliper_net::url_decode(r.header(kControlAttachmentHeader), &attachment)) {
        v->status = 400;
        v->message = "Use percent encoding for the x-caliper-control-attachment header.";
        return false;
    }
    if (header_count(r, kParameterDragHeader) && r.header(kParameterDragHeader) != "1") {
        v->status = 400;
        v->message = "Set the x-caliper-parameter-drag header to 1 or omit it.";
        return false;
    }
    v->source_panel = std::move(panel);
    v->parameter_drag = header_count(r, kParameterDragHeader) > 0;
    if (header_count(r, kControlAttachmentHeader)) v->control_attachment = std::move(attachment);
    return true;
}

// What the browser session's tokens open (THE BROWSER SESSION), and that
// /v0/session takes them only; status 0 when the request may go on.
Verdict check_browser_session(const HttpRequest& r, const Routed& routed, const std::string& origin, uint16_t port) {
    Verdict v;
    const Route rt = routed.route;
    // A used code counts as a launch code here: check() lets it reach only the exchange.
    const bool launch = origin == "launch" || origin == "used", session = origin == "ui", asset = origin == "asset";
    auto refuse = [&](const char* message) {
        v.status = 403;
        v.message = message;
        return v;
    };
    if (!launch && !session && !asset) {
        // The read-only link's page asks too, with the viewer token, and learns
        // that it reads as the viewer (on_request), without a refused request.
        if (rt == Route::Session && !(origin == "viewer" && r.method == "POST"))
            return refuse("/v0/session takes the launch code of a browser link (POST) or the browser access token (DELETE)");
        return v;
    }
    // Another loopback page never uses them, even when it has one.
    if (r.has_origin && !own_origin(r.origin, port))
        return refuse("the browser session's tokens are used only by the page this server serves");
    if (launch && !(rt == Route::BlueprintPage || (rt == Route::Session && r.method == "POST")))
        return refuse("the launch code opens only the blueprint page and its exchange, POST /v0/session");
    if (asset && rt != Route::BlueprintAsset) return refuse("the asset token opens only the views' files of the blueprint page");
    if (session) {
        const bool ok = (rt == Route::Command && session_command(routed.name)) || rt == Route::Approval ||
                        rt == Route::BlueprintPage || rt == Route::Audio || rt == Route::Capture ||
                        (rt == Route::Session && r.method == "DELETE");
        if (!ok)
            return refuse("the browser access token runs only the commands of the app's own instrument page, Runs "
                          "panel, project tabs and review cards");
    }
    return v;
}

}  // namespace

Verdict check(const HttpRequest& r, const TokenTable& tokens, bool command_layer) {
    return check(r, tokens, command_layer, caliper_audio::enabled());
}

Verdict check(const HttpRequest& r, const TokenTable& tokens, bool command_layer, bool audio_enabled) {
    Verdict v;
    if (r.has_origin && !caliper_net::wire::origin_allowed(r.origin)) {
        v.status = 403;
        v.message = "this Origin is not allowed";
        return v;
    }
    v.routed = route(r.method, r.path);
    const Route rt = v.routed.route;
    if (!command_layer && (rt == Route::Commands || rt == Route::Command || rt == Route::Approval)) {
        v.status = 404;
        v.message = "this app has no command layer";
        return v;
    }
    if (!audio_enabled && rt == Route::Audio) {
        v.status = 404;
        v.message = "no such endpoint in " + std::string(caliper_names::kProductHttpApiTitle) + " " CALIPER_VERSION_HTTP_API_PREFIX;
        return v;
    }
    if (v.routed.route == Route::None) {
        v.status = 404;
        v.message = starts_with(r.path, kPrefix)
                        ? "no such endpoint in " + std::string(caliper_names::kProductHttpApiTitle) + " " CALIPER_VERSION_HTTP_API_PREFIX
                        : std::string(caliper_names::kProductHttpApiTitle) + " serves only /" CALIPER_VERSION_HTTP_API_PREFIX "/";
        return v;
    }
    if (!v.routed.method_ok) {
        v.status = 405;
        v.message = std::string(r.path) + " takes " + v.routed.allow;
        return v;
    }
    std::string token_client, presented;
    bool from_query = false;
    const bool query_ok = r.method == "GET" && rt != Route::McpConnection && rt != Route::Audio;
    const std::string token_origin = tokens.find(r, query_ok, &token_client,
                                                 &v.agent_turn, &v.turn_open, &from_query, &presented,
                                                 &v.connection);
    // The browser access token never travels in an address, and a used code
    // reaches only the exchange, which revokes its session (THE BROWSER SESSION).
    if (token_origin.empty() || (token_origin == "ui" && from_query) ||
        (token_origin == "used" && !(rt == Route::Session && r.method == "POST"))) {
        v.status = 401;
        v.message = (r.method == "GET" && rt != Route::Audio)
                        ? "the session token is missing or wrong"
                        : "the session token is missing or wrong (Authorization Bearer header required)";
        return v;
    }
    if (rt == Route::McpConnection && (token_origin != "mcp" || v.turn_open)) {
        v.status = 403;
        v.message = "this endpoint requires the outside agent token";
        return v;
    }
    if (Verdict refused = check_browser_session(r, v.routed, token_origin, tokens.port); refused.status != 0) {
        refused.routed = v.routed;
        return refused;
    }
    if (rt == Route::Audio && token_origin != "ui" && token_origin != "viewer") {
        v.status = 403;
        v.message = "this endpoint requires a browser session or viewer token";
        return v;
    }
    if (token_origin == "launch" || token_origin == "ui" || token_origin == "asset" || token_origin == "used")
        v.session_credential = presented;
    if (token_origin == "viewer") {
        // The viewer token opens the blueprint page and its read-only commands (and /v0/audio when enabled).
        v.viewer = true;
        if (rt != Route::BlueprintPage && rt != Route::BlueprintAsset && rt != Route::Audio && rt != Route::Capture &&
            !(rt == Route::Command && viewer_command(v.routed.name)) &&
            !(rt == Route::Session && r.method == "POST")) {
            v.status = 403;
            v.message = "the viewer token opens only the blueprint page, its views' files, the audio, the capture, "
                        "the exchange of a browser link and these commands: ";
            for (const char* name : kViewerCommands)
                v.message += (name == kViewerCommands.front() ? "" : ", ") + std::string(name);
            return v;
        }
    }
    // The token decides who asks, on every route: the command table an
    // agent's token is shown, and a command's origin and client below.
    v.origin = token_origin;
    if (token_origin == "mcp") {
        const std::string turn = r.header("x-caliper-turn");
        if (v.turn_open) v.agent_turn = v.connection + "/" + turn;
    }
    v.client = token_client;
    const std::string length = trim(r.header("content-length"));
    if (rt == Route::Command) {
        for (const char* h : {"authorization", "content-length", "content-type", "x-caliper-group",
                              "x-caliper-preview", "x-caliper-turn"}) {
            if (header_count(r, h) > 1) {
                v.status = 400;
                v.message = std::string("the ") + h + " header is repeated";
                return v;
            }
        }
        if (header_count(r, "transfer-encoding") > 0) {
            v.status = 501;
            v.message = "Transfer-Encoding is not accepted; send the body with Content-Length";
            return v;
        }
        if (header_count(r, "content-length") == 0) {
            v.status = 411;
            v.message = "a command's arguments come with Content-Length";
            return v;
        }
        if (length.empty() || length.find_first_not_of("0123456789") != std::string::npos) {
            v.status = 400;
            v.message = "Content-Length is not a number";
            return v;
        }
        if (length.size() > 18 || std::stoull(length) > kMaxCommandBody) {
            v.status = 413;
            v.message = "a command's arguments are at most 1 MiB";
            return v;
        }
        v.body_ok = true;
        std::string type = lower(r.header("content-type"));
        type = trim(type.substr(0, type.find(';')));
        if (type != "application/json") {
            v.status = 415;
            v.message = "a command's arguments are application/json";
            return v;
        }
        if (v.viewer) {
            // The viewer token's commands come from the viewer origin; a
            // request that claims another beside it is refused, as before.
            const std::string claimed = r.header("x-caliper-origin");
            if (header_count(r, "x-caliper-origin") > 1 || (header_count(r, "x-caliper-origin") > 0 && claimed != "viewer")) {
                v.status = 400;
                v.message = "with the viewer token, X-Caliper-Origin is viewer";
                return v;
            }
        }
        if (!control_context(r, token_origin == "ui" && token_client == "browser", &v)) return v;
        // The token decides the origin; X-Caliper-Origin is ignored, so no
        // request becomes api by leaving it out or by naming another origin.
        v.origin = token_origin;
        return v;
    }
    if (rt == Route::Audio) {
        if (header_count(r, "authorization") > 1) {
            v.status = 400;
            v.message = "the authorization header is repeated";
            return v;
        }
        if (header_count(r, "content-length") > 1) {
            v.status = 400;
            v.message = "the content-length header is repeated";
            return v;
        }
    }
    if ((!length.empty() && length != "0") || header_count(r, "transfer-encoding") > 0) {
        v.status = 413;
        v.message = std::string(caliper_names::kProductHttpApiTitle) + " " CALIPER_VERSION_HTTP_API_PREFIX " takes no request body";
        return v;
    }
    if (rt == Route::Audio) {
        AudioQuery q;
        std::string qerr;
        if (!parse_audio_query(r.query, &q, &qerr)) {
            v.status = 400;
            v.message = std::move(qerr);
            return v;
        }
        v.audio_source = std::move(q.source);
        v.audio_step = q.step;
        return v;
    }
    if (v.routed.route == Route::Launch && !plausible_instrument_id(v.routed.instrument_id)) {
        v.status = 400;
        v.message =
            "not an instrument id: an id is 1 to 128 characters of lowercase a-z, 0-9, and '-', in non-empty dot-separated segments";
        return v;
    }
    if (rt == Route::Approval && !plausible_approval_id(v.routed.name)) {
        v.status = 400;
        v.message = "not an approval id: an id is 1 to 128 characters of A-Z, a-z, 0-9, '.', '_', ':' and '-'";
        return v;
    }
    return v;
}

BodyShape body_shape(const std::string& body) {
    if (!caliper_net::valid_utf8(body.data(), body.size())) return BodyShape::NotJson;
    ShapeReader rd{body.data(), body.data() + body.size()};
    rd.ws();
    const bool object = rd.p < rd.end && *rd.p == '{';
    if (!rd.value(0)) return rd.too_deep ? BodyShape::TooDeep : BodyShape::NotJson;
    rd.ws();
    if (rd.p != rd.end) return BodyShape::NotJson;
    return object ? BodyShape::Object : BodyShape::NotObject;
}

CommandRequest run_control_request(const std::string& op, const std::string& name, const caliper_net::Json& value,
                                   std::uint32_t count) {
    CommandRequest request;
    auto args = caliper_net::Json::object();
    if (op == CALIPER_NET_OP_SET || op == CALIPER_NET_OP_RUN) {
        request.name = op == CALIPER_NET_OP_SET ? "run.set_param" : "run.action";
        args.set("name", name);
        if (op == CALIPER_NET_OP_SET) args.set("value", value);
    } else {
        request.name = "run.pause";
        args.set("op", op);
        if (op == CALIPER_NET_OP_STEP && count) args.set("count", static_cast<int64_t>(count));
    }
    request.args = args.dump();
    return request;
}

std::string command_error_json(const std::string& id, const std::string& code, const std::string& message,
                               const std::string& where) {
    caliper_net::Json e = caliper_net::Json::object();
    e.set("code", code);
    e.set("message", message);
    e.set("where", where);
    caliper_net::Json j = caliper_net::Json::object();
    j.set("id", id);
    j.set("ok", false);
    j.set("error", e);
    return j.dump();
}

std::string error_json(const std::string& message) {
    caliper_net::Json j = caliper_net::Json::object();
    j.set("error", message);
    return j.dump();
}

// ---- the server ---------------------------------------------------------------------------

// Why a result envelope refuses its command, or "" for a success.
std::string envelope_refusal(const std::string& reply) {
    caliper_net::Json envelope;
    std::string why;
    if (!caliper_net::Json::parse(reply.data(), reply.size(), &envelope, &why)) return "The command gave no result.";
    const auto* ok = envelope.find("ok");
    if (ok && ok->is_bool() && ok->as_bool()) return {};
    const auto* error = envelope.find("error");
    const auto* message = error && error->is_object() ? error->find("message") : nullptr;
    return message && message->is_string() && !message->as_string().empty() ? message->as_string()
                                                                            : std::string("The command failed.");
}

// POST /v0/instruments/{id}/launch answers its app.launch as a plain endpoint
// does: the result alone, or the refusal with its code. A launch that waits for
// the person gives the approval ID of the command, for GET /v0/approvals/{id}.
std::pair<int, std::string> launch_answer(const std::string& envelope) {
    caliper_net::Json reply;
    std::string why;
    if (!caliper_net::Json::parse(envelope.data(), envelope.size(), &reply, &why))
        return {500, error_json("The command gave no result.")};
    if (const auto* result = reply.find("result")) return {200, result->dump()};
    caliper_net::Json out = caliper_net::Json::object();
    out.set("error", envelope_refusal(envelope));
    std::string code;
    if (const auto* error = reply.find("error"); error && error->is_object())
        for (const char* key : {"code", "approval"})
            if (const auto* value = error->find(key); value && value->is_string()) {
                out.set(key, value->as_string());
                if (std::string(key) == "code") code = value->as_string();
            }
    return {code == caliper_codes::kAppInstrumentNotFound ? 404 : 409, out.dump()};
}

// A read that waits for the next event or the next frame, with no time limit.
bool follows_without_bound(const CommandRequest& request) {
    if (request.name != "events.wait" && request.name != "page.snapshot") return false;
    caliper_net::Json args;
    std::string why;
    if (!caliper_net::Json::parse(request.args.data(), request.args.size(), &args, &why, kMaxJsonDepth)) return false;
    const auto* follow = args.find("follow");
    return follow && follow->is_bool() && follow->as_bool();
}

struct Server::Impl {
    struct Pending {
        ConnId conn = 0;
        Call::Kind kind = Call::Kind::Instruments;
        uint64_t deadline_ms = 0;
        bool layer = false;              // a command request or an approval lookup
        bool read_wait = false;  // A disconnect must release even a bounded poll.
        // The frame thread took it, and only its owner states the result: a command in the command layer,
        // or a capture that a frame has or drew.
        bool held = false;
        bool launch = false;             // the launch route, which answers as launch_answer() says
        std::unique_ptr<PendingCommand> result;   // its answer, once submit() returned
    };
    // A request for the command layer that waits for the frame thread.
    struct LayerCall {
        uint64_t ticket = 0;
        bool lookup = false;             // GET /v0/approvals/{id}
        bool launch = false;             // POST /v0/instruments/{id}/launch, the command app.launch
        CommandRequest request;          // the command, or the browser session of a lookup
        std::string approval;            // the lookup's approval id
    };
    struct Encode {
        uint64_t ticket = 0;
        uint32_t w = 0, h = 0;
        std::vector<uint8_t> rgba;
    };

    const Options& opt;
    const std::string blueprint_policy = page_policy(opt.blueprint_page_html);
    std::unique_ptr<caliper_net::Hub> hub;
    std::thread hub_thread;

    mutable std::mutex mu;               // everything below
    std::map<uint64_t, Pending> pending;
    std::vector<Call> queue;             // not yet taken by the frame thread
    std::vector<LayerCall> layer_queue;  // not yet taken by the frame thread
    // The viewer controls that the frame thread handed to the command layer. The end of the command
    // tells the hub through the gate. The entry keeps a command alive while its workspace opens, and
    // passes on a refusal of the gateway itself. Frame thread only.
    struct StreamCommand {
        std::shared_ptr<caliper_net::ControlGate> control;
        std::unique_ptr<PendingCommand> result;
    };
    std::vector<StreamCommand> stream_commands;
    std::shared_ptr<CommandGateway> gateway;
    AudioLookup audio_lookup;
    std::uint64_t gateway_generation = 0;
    struct RequestContext {
        std::uint64_t generation;
        std::string turn;
        std::shared_ptr<const std::atomic<bool>> open;
    };
    // Accessed on the hub thread, or after it joins.
    std::map<ConnId, std::string> connections;
    size_t held = 0;                     // commands in `pending` with held set
    std::vector<uint64_t> undrawn;       // captures that a frame gave back, for the next take()
    uint64_t next_ticket = 1;
    bool stopping = false;
    Stats st;
    // Read without the lock: the calls for the next take(), layer_queue.size() and held.
    std::atomic<size_t> queued{0}, layer_waiting{0}, held_count{0};
    std::atomic<uint64_t> next_command{1};

    std::mutex enc_mu;
    std::condition_variable enc_cv;
    std::deque<Encode> enc_jobs;
    bool enc_stop = false;
    std::thread enc_thread;

    explicit Impl(const Options& o, Server* s) : opt(o), server(s) {}
    Server* server;   // its token table

    // The tokens, with this server's port for the browser session's Origin rule.
    TokenTable table() const {
        TokenTable t = server->tokens();
        t.port = hub->port();
        return t;
    }

    std::shared_ptr<CommandGateway> current_gateway() const {
        std::lock_guard<std::mutex> g(mu);
        return gateway;
    }

    AudioLookup current_audio_lookup() const {
        std::lock_guard<std::mutex> g(mu);
        return audio_lookup;
    }

    // Under mu: the counters read without the lock.
    void publish_counts() {
        queued.store(queue.size() + undrawn.size());
        layer_waiting.store(layer_queue.size());
        held_count.store(held);
    }

    // On the hub's thread. False relays the control, because no session owns the runs of this server.
    bool control(const caliper_net::wire::Control& op, const std::shared_ptr<caliper_net::ControlGate>& gate) {
        std::lock_guard<std::mutex> lock(mu);
        // A stand-alone server can relay directly. A workspace switch cannot
        // silently turn a session server into a relay.
        if (!gateway && !gateway_generation) return false;
        // The hub limits outstanding routes. Also respect the shared frame admission limit.
        if (!gateway || layer_queue.size() >= opt.max_commands) {
            gate->finish(gateway ? "Too many commands already wait to run. Try again later."
                                 : "The app has no open workspace.");
            return true;
        }
        LayerCall call;
        call.request = run_control_request(op.op, op.name.value_or(""), op.value, op.count.value_or(0));
        call.request.origin = "viewer";
        call.request.stream_control = gate;
        call.request.id = "viewer-" + std::to_string(next_ticket++) + "-" + std::to_string(op.request_id);
        layer_queue.push_back(std::move(call));
        publish_counts();
        return true;
    }

    // On the frame thread, each frame.
    void poll_stream_commands() {
        for (auto it = stream_commands.begin(); it != stream_commands.end();) {
            if (it->result && !it->result->ready()) {
                ++it;
                continue;
            }
            // Only a refusal before the command queue still finds the gate open here.
            it->control->finish(it->result ? envelope_refusal(it->result->envelope())
                                           : std::string("The command layer did not take the control."));
            it = stream_commands.erase(it);
        }
    }

    // Every answer of a plain request goes through here. The WebSocket layer
    // adds Cache-Control: no-store and Connection: close to every response.
    void answer(ConnId c, int status, const std::string& type, std::string body,
                std::vector<std::pair<std::string, std::string>> extra = {}) {
        extra.emplace_back("X-Content-Type-Options", "nosniff");
        {
            std::lock_guard<std::mutex> g(mu);
            if (status >= 200 && status < 300) ++st.answered;
            else if (status >= 400 && status < 500) ++st.refused;
            else if (status == 503) ++st.busy;
            else if (status == 504) ++st.timeouts;
        }
        hub->respond(c, status, type, std::move(body), std::move(extra));
    }

    void answer_error(ConnId c, int status, const std::string& message,
                      std::vector<std::pair<std::string, std::string>> extra = {}) {
        answer(c, status, "application/json", error_json(message), std::move(extra));
    }

    // The blueprint page: the file of the build, which holds no data of the app.
    // It reaches nothing but its own origin, and its address, which holds a
    // token, is never sent as a referrer. It loads the WebAssembly views from its
    // own origin (GET /v0/blueprint/<name>), which compile under wasm-unsafe-eval.
    void answer_page(ConnId c, int status, std::vector<std::pair<std::string, std::string>> extra = {}) {
        extra.emplace_back("Content-Security-Policy", blueprint_policy);
        extra.emplace_back("Referrer-Policy", "no-referrer");
        answer(c, status, "text/html; charset=utf-8", opt.blueprint_page_html, std::move(extra));
    }

    void answer_audio_result(ConnId c, AudioLookupResult res) {
        if (res.status != 200) {
            answer_error(c, res.status, res.error.empty() ? "audio clip not found" : res.error);
            return;
        }
        AudioClip& clip = res.clip;
        if (clip.sample_rate < CALIPER_NET_AUDIO_MIN_RATE_HZ || clip.sample_rate > CALIPER_NET_AUDIO_MAX_RATE_HZ ||
            (clip.channels != 1 && clip.channels != 2) || clip.frames < 1 || clip.step < 0) {
            answer_error(c, 404, "source does not hold valid audio");
            return;
        }
        const uint64_t frame_bytes = static_cast<uint64_t>(clip.channels) * sizeof(float);
        if (static_cast<uint64_t>(clip.frames) > UINT64_MAX / frame_bytes) {
            answer_error(c, 413, "audio clip exceeds maximum byte limit");
            return;
        }
        const uint64_t total_bytes = static_cast<uint64_t>(clip.frames) * frame_bytes;
        if (total_bytes > CALIPER_NET_RESOURCE_MAX_BYTES || clip.pcm_bytes.size() > CALIPER_NET_RESOURCE_MAX_BYTES) {
            answer_error(c, 413, "audio clip exceeds maximum byte limit");
            return;
        }
        if (clip.pcm_bytes.size() != total_bytes) {
            answer_error(c, 404, "audio clip byte length disagrees with shape");
            return;
        }
        answer(c, 200, "application/octet-stream", std::move(clip.pcm_bytes),
               {{"X-Caliper-Sample-Rate", std::to_string(clip.sample_rate)},
                {"X-Caliper-Channels", std::to_string(clip.channels)},
                {"X-Caliper-Frames", std::to_string(clip.frames)},
                {"X-Caliper-Step", std::to_string(clip.step)}});
    }

    // The hub's thread, before a request's body is read: the body of a command
    // that came with the token and an acceptable length (Verdict::body_ok), and
    // none of any other request, so that nothing is buffered for a request
    // without the token or the right Host and Origin.
    size_t body_limit(HttpRequest& r) {
        if (!caliper_net::wire::host_allowed(r.host, hub->port())) return 0;
        const TokenTable tokens = table();
        const bool audio_on = server->audio_active();
        std::lock_guard<std::mutex> lock(mu);
        const Verdict v = check(r, tokens, gateway != nullptr, audio_on);
        if (v.routed.route != Route::Command || !v.body_ok) return 0;
        r.context = std::make_shared<RequestContext>(RequestContext{gateway_generation, v.agent_turn, v.turn_open});
        return kMaxCommandBody;
    }

    // The hub's thread: a request on any path but the stream's.
    void on_request(ConnId c, const HttpRequest& r) {
        {
            std::lock_guard<std::mutex> g(mu);
            ++st.requests;
        }
        const std::shared_ptr<CommandGateway> gw = current_gateway();
        const TokenTable tokens = table();
        const bool audio_on = server->audio_active();
        const Verdict v = check(r, tokens, gw != nullptr, audio_on);
        if (v.status == 401) {
            const std::vector<std::pair<std::string, std::string>> bearer = {{"WWW-Authenticate", "Bearer realm=\"caliper\""}};
            // The page reads with the same token, is refused, and says how to open it again.
            if (v.routed.route == Route::BlueprintPage && !opt.blueprint_page_html.empty()) answer_page(c, 401, bearer);
            else answer_error(c, 401, v.message, bearer);
            return;
        }
        if (v.status == 405) {
            answer_error(c, 405, v.message, {{"Allow", v.routed.allow}});
            return;
        }
        if (v.status != 0) {
            answer_error(c, v.status, v.message);
            return;
        }
        Call call;
        LayerCall layer;
        const auto head = std::static_pointer_cast<const RequestContext>(r.context);
        bool to_layer = false;
        // The caller of a command is the token's, whatever the request says.
        const auto from_caller = [&](CommandRequest& request) {
            request.id = "api-" + std::to_string(next_command.fetch_add(1));
            request.origin = v.origin;
            request.client = v.client;
            request.connection = v.connection;
            request.group = r.header("x-caliper-group");
        };
        switch (v.routed.route) {
            case Route::McpConnection: {
                const std::string token = server->issue_token("mcp");
                if (hub->hold(c, token)) connections.emplace(c, token);
                else server->revoke_token(token);
                return;
            }
            case Route::Info:
                answer(c, 200, "application/json", opt.info_json);
                return;
            case Route::Session: {
                // check() passed: a POST carries the launch code or the viewer
                // token, a DELETE the session token.
                if (v.viewer) {
                    caliper_net::Json j = caliper_net::Json::object();
                    j.set("origin", "viewer");
                    if (audio_on) j.set("audio", true);
                    answer(c, 200, "application/json", j.dump());
                    return;
                }
                if (v.origin == "used") {
                    server->end_session_at_reuse(v.session_credential);
                    answer_error(c, 401, "the launch code was used already, so the session it opened has ended",
                                 {{"WWW-Authenticate", "Bearer realm=\"caliper\""}});
                    return;
                }
                if (r.method == "DELETE") {
                    server->end_session_of(v.session_credential, "the page closed");
                    answer(c, 200, "application/json", "{\"ended\":true}");
                    return;
                }
                std::string body = server->exchange_launch_code(v.session_credential);
                if (body.empty()) {
                    answer_error(c, 401, "the launch code is used or expired; open the page again from the app",
                                 {{"WWW-Authenticate", "Bearer realm=\"caliper\""}});
                    return;
                }
                answer(c, 200, "application/json", std::move(body), {{"Referrer-Policy", "no-referrer"}});
                return;
            }
            case Route::BlueprintPage:
                if (opt.blueprint_page_html.empty()) {
                    answer_error(c, 404, "this build has no blueprint page");
                    return;
                }
                answer_page(c, 200);
                return;
            case Route::BlueprintAsset: {
                // One of three fixed names in one folder: the request picks the
                // name from kBlueprintAssets, never a path.
                std::string body;
                if (opt.blueprint_assets_dir.empty() || !read_blueprint_asset(opt.blueprint_assets_dir, v.routed.name, &body)) {
                    answer_error(c, 404, "this build has no " + v.routed.name);
                    return;
                }
                const bool wasm = ends_with(v.routed.name, ".wasm");
                answer(c, 200, wasm ? "application/wasm" : "text/javascript; charset=utf-8", std::move(body),
                       {{"Cache-Control", "no-store"}, {"Referrer-Policy", "no-referrer"}});
                return;
            }
            case Route::Commands:
                // An agent's token is not shown the person's own commands.
                answer(c, 200, "application/json",
                       v.origin == "mcp" || v.origin == "agent" ? gw->agent_table_json() : gw->table_json());
                return;
            case Route::Command: {
                // check() passed: the Content-Length is a number of at most 1 MiB.
                if (r.body.size() != (size_t)std::stoull(trim(r.header("content-length")))) {
                    // The command layer arrived between the head and here, so
                    // the body was not read with the request.
                    answer_error(c, 503, "the body was not read; send the request again", {{"Retry-After", "1"}});
                    return;
                }
                from_caller(layer.request);
                const std::string& id = layer.request.id;
                switch (body_shape(r.body)) {
                    case BodyShape::NotJson:
                        answer_error(c, 400, "the body is not JSON");
                        return;
                    case BodyShape::TooDeep:
                        answer(c, 200, "application/json",
                               command_error_json(id, caliper_codes::kCommandInvalidArgs,
                                                  "The arguments nest more than 64 levels deep.", "args"));
                        return;
                    case BodyShape::NotObject:
                        answer(c, 200, "application/json",
                               command_error_json(id, caliper_codes::kCommandInvalidArgs, "The arguments are a JSON object.",
                                                  "args"));
                        return;
                    case BodyShape::Object:
                        break;
                }
                layer.request.name = v.routed.name;
                layer.request.args = r.body;
                // The head fixes the turn. The check above still rejects a revoked token.
                if (head) {
                    layer.request.agent_turn = head->turn;
                    layer.request.turn_open = head->open;
                }
                layer.request.preview = r.header("x-caliper-preview");
                layer.request.source_panel = v.source_panel;
                layer.request.parameter_drag = v.parameter_drag;
                layer.request.control_attachment = v.control_attachment;
                to_layer = true;
                break;
            }
            case Route::Approval:
                layer.lookup = true;
                layer.approval = v.routed.name;
                if (v.origin == "ui" && v.client == "browser") {
                    layer.request.origin = v.origin;
                    layer.request.connection = v.connection;
                }
                to_layer = true;
                break;
            case Route::Capture:
                if (!opt.capture_unavailable.empty()) {
                    answer_error(c, 501, opt.capture_unavailable);
                    return;
                }
                call.kind = Call::Kind::Capture;
                call.origin = v.origin;
                call.client = v.client;
                call.connection = v.connection;
                break;
            case Route::Instruments:
                call.kind = Call::Kind::Instruments;
                break;
            case Route::Launch: {
                caliper_net::Json args = caliper_net::Json::object();
                args.set("id", v.routed.instrument_id);
                from_caller(layer.request);
                layer.request.name = "app.launch";
                layer.request.args = args.dump();
                layer.request.agent_turn = v.agent_turn;
                layer.request.turn_open = v.turn_open;
                layer.launch = true;
                to_layer = true;
                break;
            }
            case Route::Audio: {
                if (AudioLookup lookup = current_audio_lookup()) {
                    answer_audio_result(c, lookup(v.audio_source, v.audio_step));
                    return;
                }
                call.kind = Call::Kind::Audio;
                call.audio_source = v.audio_source;
                call.audio_step = v.audio_step;
                call.origin = v.origin;
                call.client = v.client;
                break;
            }
            default:   // the stream path never reaches here (http_door.h)
                answer_error(c, 404, "no such endpoint in " + std::string(caliper_names::kProductHttpApiTitle) + " " CALIPER_VERSION_HTTP_API_PREFIX);
                return;
        }
        const bool follows = to_layer && !layer.lookup && follows_without_bound(layer.request);
        std::string busy;
        bool no_layer = false;
        bool workspace_changed = false;
        {
            std::lock_guard<std::mutex> g(mu);
            const size_t waiting = pending.size() - held;
            size_t commands = held;
            for (const LayerCall& l : layer_queue)
                if (!l.lookup) ++commands;
            if (stopping) {
                busy = "the app is closing";
            } else if (to_layer && !gateway) {
                no_layer = true;
            } else if (to_layer && !layer.lookup && !layer.launch && (!head || head->generation != gateway_generation)) {
                // Only the body of a command arrives after its head.
                workspace_changed = true;
            } else if (waiting >= opt.max_pending) {
                busy = "the app is busy: " + std::to_string(waiting) + " requests are waiting for it";
            } else if (to_layer && !layer.lookup && commands >= opt.max_commands) {
                busy = "the command layer is busy: " + std::to_string(commands) +
                       " commands are active or queued";
            } else {
                const uint64_t ticket = next_ticket++;
                Pending& p = pending[ticket];
                p.conn = c;
                p.kind = call.kind;
                p.deadline_ms = caliper_net::monotonic_ms() + (uint64_t)opt.frame_timeout_ms;
                p.layer = to_layer;
                p.launch = layer.launch;
                p.read_wait = to_layer && (layer.request.name == "events.wait" || layer.request.name == "page.snapshot");
                if (to_layer) {
                    layer.ticket = ticket;
                    layer_queue.push_back(std::move(layer));
                } else {
                    call.ticket = ticket;
                    queue.push_back(call);
                }
                publish_counts();
            }
        }
        if (workspace_changed) answer_error(c, 409, "the workspace changed before the command arrived");
        else if (no_layer) answer_error(c, 404, "this app has no command layer");
        else if (!busy.empty()) answer_error(c, 503, busy, {{"Retry-After", "1"}});
        // A request that waits without a bound ends with its client. After another request, a client can end
        // its sending side and still read the answer.
        else if (follows) hub->watch_end(c);
    }

    // Answers the held commands that the command layer has answered. Called on
    // the frame thread (take()) and the hub's thread (on_tick()); it never
    // waits for the command layer.
    void poll_commands() {
        if (held_count.load() == 0) return;
        struct Done {
            ConnId conn;
            bool launch;
            std::unique_ptr<PendingCommand> result;
        };
        std::vector<Done> done;
        {
            std::lock_guard<std::mutex> g(mu);
            for (auto it = pending.begin(); it != pending.end();) {
                if (it->second.result && it->second.result->ready()) {
                    done.push_back({it->second.conn, it->second.launch, std::move(it->second.result)});
                    --held;
                    it = pending.erase(it);
                } else {
                    ++it;
                }
            }
            publish_counts();
        }
        for (auto& d : done) {
            std::string envelope = d.result->envelope();
            std::vector<std::pair<std::string, std::string>> headers;
            if (const auto completed = d.result->completed())
                headers.emplace_back("X-Caliper-Completed", std::to_string(completed));
            auto reply = d.launch ? launch_answer(envelope) : std::make_pair(200, std::move(envelope));
            answer(d.conn, reply.first, "application/json", std::move(reply.second), std::move(headers));
        }
    }

    // Only a call that still needs the frame thread can expire here.
    void on_tick() {
        poll_commands();
        const uint64_t now = caliper_net::monotonic_ms();
        std::vector<ConnId> late;
        {
            std::lock_guard<std::mutex> g(mu);
            for (auto it = pending.begin(); it != pending.end();) {
                // Once the frame holds a command or a capture, only its owner can state the result.
                if (it->second.held || it->second.deadline_ms > now) {
                    ++it;
                    continue;
                }
                late.push_back(it->second.conn);
                const uint64_t t = it->first;
                queue.erase(std::remove_if(queue.begin(), queue.end(),
                                           [t](const Call& q) { return q.ticket == t; }),
                            queue.end());
                layer_queue.erase(std::remove_if(layer_queue.begin(), layer_queue.end(),
                                                 [t](const LayerCall& q) { return q.ticket == t; }),
                                  layer_queue.end());
                it = pending.erase(it);
            }
            publish_counts();
        }
        const std::string why = "the app did not answer within " +
                                std::to_string(opt.frame_timeout_ms) + " ms";
        for (ConnId conn : late) answer_error(conn, 504, why);
    }

    // Takes a call out of `pending`; false when it timed out or was answered.
    bool claim(uint64_t ticket, ConnId* conn) {
        std::lock_guard<std::mutex> g(mu);
        auto it = pending.find(ticket);
        if (it == pending.end()) return false;
        *conn = it->second.conn;
        if (it->second.held && it->second.layer) --held;
        pending.erase(it);
        publish_counts();
        return true;
    }

    // The frame thread, from take(): hands one request to the command layer.
    void serve_layer(const std::shared_ptr<CommandGateway>& gw, LayerCall l) {
        ConnId c = 0;
        if (!gw) {
            if (claim(l.ticket, &c)) answer_error(c, 404, "this app has no command layer");
            return;
        }
        if (l.lookup) {
            std::string body = gw->approval_json(l.approval, l.request.connection);
            if (claim(l.ticket, &c)) answer(c, 200, "application/json", std::move(body));
            return;
        }
        std::unique_ptr<PendingCommand> result = gw->submit(std::move(l.request));
        if (!result) {
            if (claim(l.ticket, &c)) answer_error(c, 500, "the command layer did not take the command");
            return;
        }
        std::lock_guard<std::mutex> g(mu);
        auto it = pending.find(l.ticket);
        if (it != pending.end()) it->second.result = std::move(result);
    }

    void encoder() {
        for (;;) {
            Encode job;
            {
                std::unique_lock<std::mutex> g(enc_mu);
                enc_cv.wait(g, [this] { return enc_stop || !enc_jobs.empty(); });
                if (enc_stop) return;
                job = std::move(enc_jobs.front());
                enc_jobs.pop_front();
            }
            {
                // Skip the work for a call that has timed out meanwhile.
                std::lock_guard<std::mutex> g(mu);
                if (!pending.count(job.ticket)) continue;
            }
            std::string png;
            const bool ok = opt.encode_png && opt.encode_png(job.rgba.data(), job.w, job.h, &png);
            ConnId c = 0;
            if (!claim(job.ticket, &c)) continue;
            if (ok) answer(c, 200, "image/png", std::move(png));
            else answer_error(c, 500, "the frame could not be encoded as a PNG");
        }
    }
};

Server::Server(Options o)
    : opt_(std::move(o)), api_connection_(caliper_net::random_token()), viewer_connection_(caliper_net::random_token()) {}

TokenTable Server::tokens() const {
    TokenTable t;
    t.entries.push_back({opt_.token, "api", {}, {}, {}, api_connection_});
    if (!opt_.mcp_token.empty()) t.entries.push_back({opt_.mcp_token, "mcp"});
    if (!opt_.viewer_token.empty()) t.entries.push_back({opt_.viewer_token, "viewer", {}, {}, {}, viewer_connection_});
    const uint64_t now = now_ms();
    std::lock_guard<std::mutex> g(issued_mu_);
    t.entries.insert(t.entries.end(), issued_.begin(), issued_.end());
    // The launch code counts until it is used or its life ends.
    if (!browser_.code.empty() && now - browser_.code_made_ms < (uint64_t)opt_.launch_code_life_ms)
        t.entries.push_back({browser_.code, "launch"});
    if (!browser_.token.empty()) {
        // Its commands carry the client browser, so that the card and the
        // journal name the browser page, and approval.decide knows its session.
        t.entries.push_back({browser_.token, "ui", "browser", {}, {}, browser_.connection});
        t.entries.push_back({browser_.asset_token, "asset"});
    }
    // A second use of the code that opened the session, within the code's
    // life, ends it (RFC 6749, section 4.1.2): POST /v0/session takes it once
    // more, only to revoke. After that life the code is only a wrong token,
    // so that a link that a history keeps or a browser preloads ends nothing.
    if (!browser_.used_code.empty() && now - browser_.used_code_made_ms < (uint64_t)opt_.launch_code_life_ms)
        t.entries.push_back({browser_.used_code, "used"});
    return t;
}

caliper_net::HubOptions::StreamAccess Server::stream_access(const std::string& presented) const {
    using A = caliper_net::HubOptions::StreamAccess;
    if (presented.empty()) return A::kRefused;
    // Every token is compared, in constant time each, whichever matches.
    const TokenTable t = tokens();
    std::string origin;
    for (const auto& e : t.entries)
        if (!e.token.empty() && caliper_net::wire::token_equal(presented, e.token) && origin.empty()) origin = e.origin;
    if (origin == "api") return A::kFull;
    if (origin == "mcp" || origin == "agent") return A::kWatch;
    return A::kRefused;   // the viewer token, the browser session's, a revoked or an unknown one
}

std::string Server::issue_token(const std::string& origin, const std::string& client) {
    if (origin != "agent" && origin != "mcp") return {};
    if (client.size() > 32 || client.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos) return {};
    std::lock_guard<std::mutex> g(issued_mu_);
    const std::string t = fresh_token_locked();
    TokenTable::Entry entry{t, origin, client, {}, {}, caliper_net::random_token()};
    if (origin == "mcp") entry.open = std::make_shared<std::atomic<bool>>(true);
    issued_.push_back(std::move(entry));
    return t;
}

std::string Server::set_chat_turn(const std::string& token, bool open) {
    std::lock_guard<std::mutex> g(issued_mu_);
    for (auto& entry : issued_) {
        if (entry.token == token && entry.client == "chat" && entry.origin == "agent") {
            if (entry.open) entry.open->store(false);
            entry.open = open ? std::make_shared<std::atomic<bool>>(true) : nullptr;
            entry.turn = open ? caliper_net::random_token() : "";
            return entry.turn;
        }
    }
    return {};
}

void Server::revoke_token(const std::string& token) {
    std::lock_guard<std::mutex> g(issued_mu_);
    for (auto it = issued_.begin(); it != issued_.end(); ++it) {
        if (it->token != token) continue;
        if (it->open) it->open->store(false);
        issued_.erase(it);
        return;
    }
}

uint64_t Server::now_ms() const { return opt_.now_ms ? opt_.now_ms() : caliper_net::monotonic_ms(); }

bool Server::audio_active() const {
    return opt_.audio.has_value() ? *opt_.audio : caliper_audio::enabled();
}

std::string Server::fresh_token_locked() const {
    for (;;) {
        std::string t = caliper_net::random_token();
        bool taken = t == opt_.token || t == opt_.mcp_token || t == opt_.viewer_token || t == browser_.code ||
                     t == browser_.token || t == browser_.asset_token;
        for (const auto& e : issued_) taken = taken || e.token == t;
        if (!taken) return t;
    }
}

bool Server::clear_session_locked() {
    const bool live = !browser_.code.empty() || !browser_.token.empty();
    browser_.code.clear();
    browser_.used_code.clear();
    browser_.used_code_made_ms = 0;
    browser_.token.clear();
    browser_.asset_token.clear();
    browser_.code_made_ms = 0;
    browser_.connection.clear();
    return live;
}

std::string Server::issue_launch_code() {
    bool ended = false;
    std::string code;
    {
        std::lock_guard<std::mutex> g(issued_mu_);
        ended = clear_session_locked();
        browser_.code = code = fresh_token_locked();
        browser_.code_made_ms = now_ms();
    }
    if (opt_.log) {
        if (ended) opt_.log("browser session ended: a new link replaced it");
        opt_.log("browser link made");
    }
    return code;
}

std::string Server::exchange_launch_code(const std::string& code) {
    std::string token, asset;
    {
        std::lock_guard<std::mutex> g(issued_mu_);
        // Checked again under the lock: another exchange, a new link or the
        // end of the session may have come since the request's check.
        if (browser_.code.empty() || !caliper_net::wire::token_equal(code, browser_.code) ||
            now_ms() - browser_.code_made_ms >= (uint64_t)opt_.launch_code_life_ms)
            return {};
        browser_.used_code = browser_.code;
        browser_.used_code_made_ms = browser_.code_made_ms;
        browser_.code.clear();
        browser_.code_made_ms = 0;
        browser_.token = token = fresh_token_locked();
        browser_.asset_token = asset = fresh_token_locked();
        browser_.connection = caliper_net::random_token();
    }
    if (opt_.log) opt_.log("browser session opened");
    caliper_net::Json j = caliper_net::Json::object();
    j.set("token", token);
    j.set("asset_token", asset);
    j.set("origin", "ui");
    if (audio_active()) j.set("audio", true);
    return j.dump();
}

void Server::end_session(const std::string& why) {
    bool ended = false;
    {
        std::lock_guard<std::mutex> g(issued_mu_);
        ended = clear_session_locked();
    }
    if (ended && opt_.log) opt_.log("browser session ended: " + why);
}

void Server::end_session_of(const std::string& token, const std::string& why) {
    {
        std::lock_guard<std::mutex> g(issued_mu_);
        if (browser_.token.empty() || !caliper_net::wire::token_equal(token, browser_.token)) return;
        clear_session_locked();
    }
    if (opt_.log) opt_.log("browser session ended: " + why);
}

void Server::end_session_at_reuse(const std::string& code) {
    {
        std::lock_guard<std::mutex> g(issued_mu_);
        if (browser_.used_code.empty() || !caliper_net::wire::token_equal(code, browser_.used_code) ||
            now_ms() - browser_.used_code_made_ms >= (uint64_t)opt_.launch_code_life_ms)
            return;
        clear_session_locked();
    }
    if (opt_.log) opt_.log("browser session ended: its launch code came a second time");
}

bool Server::session_open() const {
    std::lock_guard<std::mutex> g(issued_mu_);
    return !browser_.token.empty();
}

std::string Server::browser_connection() const {
    std::lock_guard<std::mutex> g(issued_mu_);
    return browser_.connection;
}

Server::~Server() { stop(); }

bool Server::start(std::string* err) {
    if (impl_) {
        *err = std::string(caliper_names::kProductHttpApiTitle) + " is running already";
        return false;
    }
    if (!caliper_net::valid_token(opt_.token)) {
        *err = "the session token must be 22 to 128 characters of A-Z, a-z, 0-9, '_' and '-'";
        return false;
    }
    if (!opt_.viewer_token.empty() && (!caliper_net::valid_token(opt_.viewer_token) || opt_.viewer_token == opt_.token)) {
        *err = "the viewer token must be a valid token other than the session token";
        return false;
    }
    if (!opt_.mcp_token.empty() && (!caliper_net::valid_token(opt_.mcp_token) || opt_.mcp_token == opt_.token ||
                                    opt_.mcp_token == opt_.viewer_token)) {
        *err = "the mcp token must be a valid token other than the session and viewer tokens";
        return false;
    }
    auto m = std::make_unique<Impl>(opt_, this);
    Impl* p = m.get();
    m->gateway = gateway_;
    m->audio_lookup = audio_lookup_ ? audio_lookup_ : opt_.lookup_audio;
    caliper_net::HubOptions h;
    h.port = opt_.port;
    h.token = opt_.token;
    h.software_version = opt_.software_version;
    h.allow_control = opt_.allow_control;
    h.allow_audio = audio_active();
    h.log = opt_.log;
    h.stream_path = kStreamPath;
    h.stream_alias = kStreamAlias;
    h.on_request = [p](ConnId c, const HttpRequest& r) { p->on_request(c, r); };
    h.on_disconnect = [this, p](ConnId c) {
        // Release a reader even if the workspace has no more events or frames.
        {
            std::lock_guard<std::mutex> lock(p->mu);
            for (auto it = p->pending.begin(); it != p->pending.end();) {
                if (it->second.conn != c || !it->second.read_wait) {
                    ++it;
                    continue;
                }
                if (it->second.held) --p->held;
                const auto ticket = it->first;
                p->layer_queue.erase(std::remove_if(p->layer_queue.begin(), p->layer_queue.end(),
                    [ticket](const Impl::LayerCall& call) { return call.ticket == ticket; }), p->layer_queue.end());
                it = p->pending.erase(it);
            }
            p->publish_counts();
        }
        const auto it = p->connections.find(c);
        if (it == p->connections.end()) return;
        revoke_token(it->second);
        p->connections.erase(it);
    };
    h.on_tick = [p] { p->on_tick(); };
    h.on_control = [p](const auto& op, const auto& gate) { return p->control(op, gate); };
    h.tick_ms = 50;
    h.body_limit = [p](HttpRequest& r) { return p->body_limit(r); };
    // The stream: the person's token may control a run (with allow_control);
    // the API file's token and the agents' watch it and may not. The viewer
    // token never opens it.
    h.stream_access = [this](const std::string& t) { return stream_access(t); };
    m->hub = std::make_unique<caliper_net::Hub>(std::move(h));
    if (!m->hub->listen(err)) return false;
    m->enc_thread = std::thread([p] { p->encoder(); });
    m->hub_thread = std::thread([p] { p->hub->run(); });
    impl_ = std::move(m);
    return true;
}

void Server::stop() {
    if (!impl_) return;
    Impl& m = *impl_;
    // A closed command layer already answered each command that it had. No later frame sends these answers.
    m.poll_commands();
    std::vector<ConnId> waiting;
    {
        std::lock_guard<std::mutex> g(m.mu);
        m.stopping = true;
        for (auto& kv : m.pending) waiting.push_back(kv.second.conn);
        m.pending.clear();
        m.queue.clear();
        m.layer_queue.clear();
        m.held = 0;
        m.publish_counts();
    }
    for (ConnId c : waiting) m.answer_error(c, 503, "the app is closing");
    {
        std::lock_guard<std::mutex> g(m.enc_mu);
        m.enc_stop = true;
    }
    m.enc_cv.notify_all();
    if (m.enc_thread.joinable()) m.enc_thread.join();
    m.hub->abort();
    if (m.hub_thread.joinable()) m.hub_thread.join();
    for (const auto& connection : m.connections) revoke_token(connection.second);
    impl_.reset();
    // Quit: the browser session and any unused launch code go with the server.
    end_session("the app stopped its API");
}

uint16_t Server::port() const { return impl_ ? impl_->hub->port() : 0; }

std::string Server::base_url() const {
    return "http://127.0.0.1:" + std::to_string(port()) + "/" CALIPER_VERSION_HTTP_API_PREFIX;
}

std::string Server::stream_url() const {
    return "ws://127.0.0.1:" + std::to_string(port()) + kStreamPath;
}

std::string Server::blueprint_url() const {
    if (opt_.viewer_token.empty()) return {};
    return "http://127.0.0.1:" + std::to_string(port()) + kBlueprintPagePath + "?" + CALIPER_NET_TOKEN_PARAM + "=" +
           opt_.viewer_token;
}

std::vector<Call> Server::take() {
    std::vector<Call> out;
    if (!impl_) return out;
    Impl& m = *impl_;
    if (m.queued.load() == 0 && m.layer_waiting.load() == 0 && m.held_count.load() == 0 &&
        m.stream_commands.empty()) return out;
    m.poll_commands();
    std::vector<Impl::LayerCall> layer;
    std::shared_ptr<CommandGateway> gw;
    {
        std::lock_guard<std::mutex> g(m.mu);
        out.swap(m.queue);
        layer.swap(m.layer_queue);
        gw = m.gateway;
        for (const Impl::LayerCall& l : layer) {
            auto it = m.pending.find(l.ticket);
            if (it == m.pending.end() || l.lookup || !gw) continue;
            it->second.held = true;
            ++m.held;
        }
        // This frame has each capture whose deadline has not passed.
        const uint64_t now = caliper_net::monotonic_ms();
        const auto hold = [&](uint64_t ticket) {
            const auto it = m.pending.find(ticket);
            if (it != m.pending.end() && it->second.deadline_ms > now) it->second.held = true;
        };
        for (const Call& c : out)
            if (c.kind == Call::Kind::Capture) hold(c.ticket);
        for (uint64_t ticket : m.undrawn) hold(ticket);
        m.undrawn.clear();
        m.publish_counts();
    }
    for (Impl::LayerCall& l : layer) {
        if (const auto control = l.request.stream_control) {
            m.stream_commands.push_back({control, gw ? gw->submit(std::move(l.request)) : nullptr});
            continue;
        }
        // Only a live browser session can run its command or read its interpreter review.
        if (l.request.origin == "ui" && l.request.connection != browser_connection()) {
            if (l.lookup) {
                l.request.connection.clear();
            } else {
                ConnId c = 0;
                if (m.claim(l.ticket, &c))
                    m.answer_error(c, 401, "the browser session ended", {{"WWW-Authenticate", "Bearer realm=\"caliper\""}});
                continue;
            }
        }
        m.serve_layer(gw, std::move(l));
    }
    m.poll_commands();
    m.poll_stream_commands();
    return out;
}

void Server::reply(uint64_t ticket, int status, std::string json) {
    if (!impl_) return;
    ConnId c = 0;
    if (!impl_->claim(ticket, &c)) return;
    impl_->answer(c, status, "application/json", std::move(json));
}

void Server::reply_capture(uint64_t ticket, uint32_t w, uint32_t h, std::vector<uint8_t> rgba) {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> g(impl_->mu);
        if (!impl_->pending.count(ticket)) return;
    }
    {
        std::lock_guard<std::mutex> g(impl_->enc_mu);
        impl_->enc_jobs.push_back({ticket, w, h, std::move(rgba)});
    }
    impl_->enc_cv.notify_one();
}

void Server::return_capture(uint64_t ticket) {
    if (!impl_) return;
    std::lock_guard<std::mutex> g(impl_->mu);
    const auto it = impl_->pending.find(ticket);
    if (it == impl_->pending.end()) return;
    it->second.held = false;
    impl_->undrawn.push_back(ticket);
    impl_->publish_counts();
}

void Server::reply_audio(uint64_t ticket, AudioClip clip) {
    if (!impl_) return;
    ConnId c = 0;
    if (!impl_->claim(ticket, &c)) return;
    AudioLookupResult res;
    res.status = 200;
    res.clip = std::move(clip);
    impl_->answer_audio_result(c, std::move(res));
}

void Server::set_audio_lookup(AudioLookup lookup) {
    audio_lookup_ = lookup;
    if (!impl_) return;
    std::lock_guard<std::mutex> g(impl_->mu);
    impl_->audio_lookup = std::move(lookup);
}

void Server::set_command_gateway(std::shared_ptr<CommandGateway> gateway) {
    gateway_ = gateway;
    if (!impl_) return;
    std::vector<ConnId> dropped;
    {
        std::lock_guard<std::mutex> g(impl_->mu);
        const bool changed = impl_->gateway != gateway;
        if (changed && impl_->gateway) impl_->hub->replace_viewers();
        if (changed) ++impl_->gateway_generation;
        impl_->gateway = std::move(gateway);
        if (changed && !impl_->layer_queue.empty()) {
            // Command and approval requests waiting in layer_queue were accepted
            // for the previous gateway; refuse them now so they are never routed
            // to a replacement workspace's command layer.
            for (const Impl::LayerCall& l : impl_->layer_queue) {
                if (l.request.stream_control) {
                    // The new workspace cannot answer for the old one.
                    l.request.stream_control->finish("The workspace changed before the control ran.");
                    continue;
                }
                auto it = impl_->pending.find(l.ticket);
                if (it != impl_->pending.end()) {
                    dropped.push_back(it->second.conn);
                    impl_->pending.erase(it);
                }
            }
            impl_->layer_queue.clear();
            impl_->publish_counts();
        }
    }
    for (ConnId c : dropped) impl_->answer_error(c, 404, "this app has no command layer");
}

Stats Server::stats() const {
    if (!impl_) return {};
    std::lock_guard<std::mutex> g(impl_->mu);
    Stats s = impl_->st;
    s.pending = impl_->pending.size();
    s.commands_held = impl_->held;
    return s;
}

caliper_net::HubStats Server::hub_stats() const { return impl_ ? impl_->hub->stats() : caliper_net::HubStats(); }

}  // namespace caliper_api
