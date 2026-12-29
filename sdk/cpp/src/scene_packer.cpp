// scene_packer.cpp: 3.2 library-piece binary packers and scene state/frame encoding.
#include "scene_packer.h"
#include "protocol/net/net_sender.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <stdexcept>

namespace caliper::detail {

using caliper_net::Json;
using caliper_net::SharedBytes;
namespace wire = caliper_net::wire;

namespace {

constexpr uint32_t kPointStride = 32;
constexpr uint32_t kInfoStride = 80;
constexpr uint32_t kNanBits = 0x7FC00000u;
constexpr size_t kResourcePartBytes = size_t(8) << 20;   // 8 MiB parts matching _programs.PART_BYTES

int part_order(const std::string& part) {
    if (part == CALIPER_NET_PART_POINTS) return 0;
    if (part == CALIPER_NET_PART_LINES) return 1;
    if (part == CALIPER_NET_PART_ARROWS) return 2;
    if (part == CALIPER_NET_PART_BOXES) return 3;
    if (part == CALIPER_NET_PART_MESH) return 4;
    if (part == CALIPER_NET_PART_IMAGE) return 5;
    if (part == CALIPER_NET_PART_CAMERA) return 6;
    return 7;
}

uint32_t f32_bits(float v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, 4);
    return u;
}

float bits_f32(uint32_t u) {
    float v = 0.0f;
    std::memcpy(&v, &u, 4);
    return v;
}

uint32_t pack_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | (uint32_t(a) << 24);
}

// Convert color tensor (N, 4) u8, (N, 3) u8, (N, 4) f32, (N, 3) f32, or single color -> (N,) packed RGBA u32.
std::vector<uint32_t> extract_colors_rgba(const TensorView& colors_cpu, int64_t expected_n) {
    const int64_t n = colors_cpu.shape[0];
    const int64_t c = colors_cpu.shape[1];
    std::vector<uint8_t> u8 = copy_to_u8(colors_cpu, true);
    std::vector<uint32_t> out(static_cast<size_t>(expected_n));
    for (int64_t i = 0; i < expected_n; ++i) {
        const int64_t si = (n == 1) ? 0 : i;
        const uint8_t r = u8[static_cast<size_t>(si * c + 0)];
        const uint8_t g = u8[static_cast<size_t>(si * c + 1)];
        const uint8_t b = u8[static_cast<size_t>(si * c + 2)];
        const uint8_t a = (c == 4) ? u8[static_cast<size_t>(si * c + 3)] : 255;
        out[static_cast<size_t>(i)] = pack_rgba(r, g, b, a);
    }
    return out;
}

std::vector<uint8_t> rgba_u32_to_u8(const std::vector<uint32_t>& bits) {
    std::vector<uint8_t> out(bits.size() * 4);
    if (!bits.empty()) std::memcpy(out.data(), bits.data(), out.size());
    return out;
}

// The vertex of `count` that an index names. An index out of range, a negative one too, names the last vertex, by
// the index-clamp contract of the wire protocol.
uint32_t clamped_vertex(int32_t index, int64_t count) {
    const int64_t last = std::max<int64_t>(0, count - 1);
    return static_cast<uint32_t>(index < 0 || index > last ? last : index);
}

PackedResource make_u32_resource(const std::string& id, const std::vector<uint32_t>& words, uint32_t stride) {
    PackedResource r;
    r.id = id;
    r.stride = stride;
    r.bytes.resize(words.size() * 4);
    if (!words.empty()) std::memcpy(r.bytes.data(), words.data(), r.bytes.size());
    r.count = stride ? static_cast<uint32_t>(r.bytes.size() / stride) : 0;
    return r;
}

PackedResource make_raw_resource(const std::string& id, const void* data, size_t nbytes, uint32_t stride) {
    PackedResource r;
    r.id = id;
    r.stride = stride;
    r.bytes.resize(nbytes);
    if (nbytes > 0) std::memcpy(r.bytes.data(), data, nbytes);
    r.count = stride ? static_cast<uint32_t>(nbytes / stride) : 0;
    return r;
}

PackedResource make_info_resource(const std::vector<uint32_t>& bits) {
    float lo = std::numeric_limits<float>::infinity();
    float hi = -std::numeric_limits<float>::infinity();
    bool any_valid = false;
    bool any_nan = false;
    bool any_alpha = false;
    for (uint32_t u : bits) {
        if ((u >> 24) < 255) any_alpha = true;
        const float v = bits_f32(u);
        if (std::isnan(v)) {
            any_nan = true;
        } else {
            if (!any_valid || v < lo) lo = v;
            if (!any_valid || v > hi) hi = v;
            any_valid = true;
        }
    }
    std::vector<uint32_t> info(3, 0);
    if (any_valid) {
        info[0] = f32_bits(lo);
        info[1] = f32_bits(hi);
    }
    info[2] = ((any_nan || !any_valid) ? 1u : 0u) | (any_alpha ? 2u : 0u);
    return make_u32_resource("info", info, 12);
}

void set_rgba_param(Json& params, const std::array<uint8_t, 4>& c) {
    Json arr = Json::array();
    for (int i = 0; i < 4; ++i) arr.push(static_cast<int64_t>(c[i]));
    params.set("color", std::move(arr));
}

// A scene call refuses a batch that each viewer refuses. The text names the count and the maximum.
void check_count(const char* call, int64_t count, const char* what, int64_t most) {
    if (count > most)
        throw std::invalid_argument(std::string("scene.") + call + ": " + std::to_string(count) + " " + what +
                                    ", more than the maximum of " + std::to_string(most));
}

void check_side(const char* call, int64_t height, int64_t width) {
    check_count(call, std::max(height, width), "pixels on a side", CALIPER_NET_MAX_IMAGE_SIDE);
}

void check_labels(const char* call, const std::vector<std::string>& labels) {
    check_count(call, int64_t(labels.size()), "labels", CALIPER_NET_MAX_LABELS);
}

bool given(const std::optional<TensorView>& tv) { return tv.has_value() && !tv->empty(); }

// Checks the views of the arrays in host memory. The copy of a device array gets this check in the packing helper.
void check_views(std::initializer_list<const TensorView*> arrays,
                 std::initializer_list<const std::optional<TensorView>*> optional) {
    const auto check = [](const TensorView& tv) {
        if (tv.empty() || !tv.device.is_host()) return;
        ensure_cpu(tv);
        effective_strides(tv);
    };
    for (const TensorView* tv : arrays) check(*tv);
    for (const auto* tv : optional)
        if (*tv) check(**tv);
}

// `rows` is the count of the items that hold a color or a value.
void check_paint(const char* call, const std::optional<TensorView>& colors, const std::optional<TensorView>& values,
                 const std::string& cmap, int64_t rows) {
    if (given(colors) && given(values))
        throw std::invalid_argument(std::string("scene.") + call + ": colors and values are mutually exclusive");
    if (given(colors)) {
        if (colors->shape.size() != 2 || (colors->shape[1] != 3 && colors->shape[1] != 4))
            throw std::invalid_argument("scene colors must have shape (N, 3) or (N, 4)");
        if (colors->shape[0] != rows && colors->shape[0] != 1)
            throw std::invalid_argument("scene colors row count must match item count (or 1)");
    }
    if (given(values)) {
        if (values->numel() != rows)
            throw std::invalid_argument(std::string("scene.") + call + ": values count mismatch");
        colormap_index(cmap);  // throws for an unknown name
    }
}

void set_labels_param(Json& params, const std::vector<std::string>& labels) {
    if (labels.empty()) return;
    Json arr = Json::array();
    for (const auto& s : labels) {
        if (s.size() > CALIPER_NET_NAME_MAX) arr.push(s.substr(0, CALIPER_NET_NAME_MAX));
        else arr.push(s);
    }
    params.set("labels", std::move(arr));
}

void set_color_range_params(Json& params, const std::string& cmap, std::optional<double> vmin,
                            std::optional<double> vmax) {
    params.set("colormap", static_cast<int64_t>(colormap_index(cmap)));
    uint64_t flags = 0;
    if (vmin.has_value()) {
        params.set("vmin", *vmin);
    } else {
        flags |= CALIPER_NET_SNAP_AUTO_VMIN;
    }
    if (vmax.has_value()) {
        params.set("vmax", *vmax);
    } else {
        flags |= CALIPER_NET_SNAP_AUTO_VMAX;
    }
    params.set("flags", flags);
}

// The default budget of a scene keeps `size` of `count` items, each with `width` values in `rows`.
template <typename T>
void keep_items(std::vector<T>& rows, int64_t width, int64_t count, int64_t size) {
    if (rows.empty() || size == count) return;
    for (int64_t i = 0; i < size; ++i)
        std::memmove(rows.data() + i * width, rows.data() + kept_index(i, count, size) * width,
                     sizeof(T) * size_t(width));
    rows.resize(size_t(size * width));
}

Json kept_axes(const char* dim, int64_t count, int64_t size) {
    if (size == count) return Json();
    Json axes = Json::array();
    axes.push(payload_axis(dim, 0, 1, count, size));
    return axes;
}

void set_bbox_stats(Json& params, const std::vector<float>& coords, int64_t n, int64_t d,
                    const std::vector<float>* values) {
    Json st = Json::array();
    if (values && !values->empty()) {
        float lo = std::numeric_limits<float>::infinity();
        float hi = -std::numeric_limits<float>::infinity();
        bool any = false;
        for (float v : *values) {
            if (!std::isfinite(v)) continue;
            if (!any || v < lo) lo = v;
            if (!any || v > hi) hi = v;
            any = true;
        }
        st.push(any ? Json(double(lo)) : Json());
        st.push(any ? Json(double(hi)) : Json());
    } else {
        st.push(0.0);
        st.push(0.0);
    }
    float mn[3] = {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity(),
                   std::numeric_limits<float>::infinity()};
    float mx[3] = {-std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
                   -std::numeric_limits<float>::infinity()};
    bool any[3] = {false, false, false};
    for (int64_t i = 0; i < n; ++i) {
        for (int64_t k = 0; k < d; ++k) {
            const float v = coords[static_cast<size_t>(i * d + k)];
            if (!std::isfinite(v)) continue;
            if (!any[k] || v < mn[k]) mn[k] = v;
            if (!any[k] || v > mx[k]) mx[k] = v;
            any[k] = true;
        }
    }
    for (int64_t k = 0; k < 3; ++k) {
        if (k < d) {
            st.push(any[k] ? Json(double(mn[k])) : Json());
            st.push(any[k] ? Json(double(mx[k])) : Json());
        } else {
            st.push(0.0);
            st.push(0.0);
        }
    }
    params.set("stats", std::move(st));
}

bool clear_reaches(const SceneClearItem& c, const std::string& path) {
    if (path == c.path) return true;
    return c.recursive && (c.path.empty() || path.compare(0, c.path.size() + 1, c.path + "/") == 0);
}

bool clear_removes(const SceneClearItem& c, const std::string& path, bool item_static) {
    return clear_reaches(c, path) && (c.is_static || !item_static);
}

template <class Map, class Pred>
void erase_entries(Map& map, Pred gone) {
    for (auto it = map.begin(); it != map.end();) it = gone(*it) ? map.erase(it) : std::next(it);
}

// Takes the entity transforms of the next SCENE_TRANSFORMS out of `waiting`: the static ones before the others, in
// the order of their paths, and at most CALIPER_NET_MAX_TRANSFORMS.
SharedBytes take_scene_transforms(uint32_t sub, const std::string& view,
                                  std::map<std::string, SceneTransformItem>& waiting, bool state) {
    wire::SceneTransforms m;
    m.sub = sub;
    m.view = view;
    m.is_static = std::any_of(waiting.begin(), waiting.end(), [](const auto& t) { return t.second.is_static; });
    m.state = state;
    std::vector<float> mats;
    for (auto it = waiting.begin(); it != waiting.end() && m.paths.size() < CALIPER_NET_MAX_TRANSFORMS;) {
        const SceneTransformItem& t = it->second;
        if (t.is_static != m.is_static) {
            ++it;
            continue;
        }
        m.seq = std::max(m.seq, t.seq);
        m.stamp_ns = std::max(m.stamp_ns, t.stamp_ns);
        m.paths.push_back(t.path);
        mats.insert(mats.end(), t.matrix.begin(), t.matrix.end());
        it = waiting.erase(it);
    }
    m.matrices = wire::Section::make("matrices", CALIPER_NET_DTYPE_F32,
                                     {static_cast<int64_t>(m.paths.size()), 16}, mats.data(),
                                     mats.size() * sizeof(float));
    return caliper_net::NetSender::encode_message(m);
}

}  // namespace

void check_resource(const PackedResource& res) {
    if (res.stride == 0 || (res.stride % 4) != 0 || res.stride > CALIPER_NET_RESOURCE_STRIDE_MAX) {
        throw std::invalid_argument("resource '" + res.id + "' stride must be a positive multiple of 4 <= 256");
    }
    const uint64_t expected_u64 = static_cast<uint64_t>(res.count) * static_cast<uint64_t>(res.stride);
    const uint64_t version_max = res.width.has_value()
                                     ? static_cast<uint64_t>(CALIPER_NET_RESOURCE_TEXTURE_VERSION_MAX_BYTES)
                                     : static_cast<uint64_t>(CALIPER_NET_RESOURCE_VERSION_MAX_BYTES);
    if (expected_u64 > version_max) {
        throw std::invalid_argument("resource '" + res.id + "' exceeds maximum version size");
    }
    const size_t expected_bytes = static_cast<size_t>(expected_u64);
    if (res.bytes.size() < expected_bytes) {
        throw std::invalid_argument("resource '" + res.id + "' byte buffer smaller than count * stride");
    }
}

std::vector<SharedBytes> encode_resource_frames(const std::string& program_id, const PackedResource& res,
                                                uint64_t step, uint64_t* next_split_version) {
    check_resource(res);
    const size_t expected_bytes = static_cast<size_t>(res.count) * res.stride;
    std::vector<SharedBytes> out;
    if (expected_bytes <= kResourcePartBytes || res.count == 0) {
        wire::Resource m;
        m.program = program_id;
        m.resource = res.id;
        m.step = step;
        m.count = res.count;
        m.stride = res.stride;
        m.width = res.width;
        m.height = res.height;
        m.format = res.format;
        m.element = res.element;
        m.elements = res.elements;
        m.data = wire::Section::make(CALIPER_NET_SECTION_RESOURCE, CALIPER_NET_DTYPE_U8,
                                     {static_cast<int64_t>(expected_bytes)},
                                     expected_bytes ? res.bytes.data() : nullptr, expected_bytes);
        if (SharedBytes f = caliper_net::NetSender::encode_message(m)) out.push_back(std::move(f));
        return out;
    }

    const uint32_t per_part = std::max<uint32_t>(1u, static_cast<uint32_t>(kResourcePartBytes / res.stride));
    const uint64_t parts_u64 = (static_cast<uint64_t>(res.count) + per_part - 1) / per_part;
    if (parts_u64 > CALIPER_NET_RESOURCE_MAX_PARTS) {
        throw std::invalid_argument("resource '" + res.id + "' exceeds maximum split part count (32)");
    }
    const uint32_t parts = static_cast<uint32_t>(parts_u64);
    const uint64_t ver = next_split_version ? (*next_split_version)++ : 0;
    for (uint32_t p = 0; p < parts; ++p) {
        const uint32_t first = p * per_part;
        const uint32_t cnt = std::min(per_part, res.count - first);
        const size_t byte_off = size_t(first) * res.stride;
        const size_t byte_len = size_t(cnt) * res.stride;
        wire::Resource m;
        m.program = program_id;
        m.resource = res.id;
        m.step = step;
        m.count = res.count;
        m.stride = res.stride;
        m.width = res.width;
        m.height = res.height;
        m.format = res.format;
        m.element = res.element;
        m.elements = res.elements;
        m.split = wire::Resource::Split{ver, p, parts, first};
        m.data = wire::Section::make(CALIPER_NET_SECTION_RESOURCE, CALIPER_NET_DTYPE_U8,
                                     {static_cast<int64_t>(byte_len)}, res.bytes.data() + byte_off, byte_len);
        if (SharedBytes f = caliper_net::NetSender::encode_message(m)) out.push_back(std::move(f));
    }
    return out;
}

std::vector<SharedBytes> encode_scene_batch(uint32_t sub, const std::string& view, const SceneBatch& batch,
                                            bool state, bool piece_form, uint64_t* next_split_version) {
    std::vector<SharedBytes> frames;
    if (batch.part == CALIPER_NET_PART_CAMERA) {
        wire::SceneUpdate u;
        u.sub = sub;
        u.view = view;
        u.seq = batch.seq;
        u.stamp_ns = batch.stamp_ns;
        u.path = batch.path;
        u.part = batch.part;
        u.params = batch.params;
        u.is_static = batch.is_static;
        u.state = state;
        if (SharedBytes f = caliper_net::NetSender::encode_message(u)) frames.push_back(std::move(f));
        return frames;
    }
    if (!piece_form) return frames;

    Json res_counts = Json::object();
    for (const auto& r : batch.resources) {
        auto rframes = encode_resource_frames(batch.program_id, r, batch.step, next_split_version);
        for (auto& rf : rframes) frames.push_back(std::move(rf));
        res_counts.set(r.id, static_cast<uint64_t>(r.count));
    }

    wire::SceneUpdate u;
    u.sub = sub;
    u.view = view;
    u.seq = batch.seq;
    u.stamp_ns = batch.stamp_ns;
    u.path = batch.path;
    u.part = batch.part;
    u.params = batch.params;
    u.is_static = batch.is_static;
    u.state = state;
    u.program = batch.program_id;
    u.piece = Json::object();
    u.piece.set("name", batch.piece);
    u.piece.set("version", int64_t(1));
    u.resources = std::move(res_counts);
    u.names = batch.names;
    u.axes = batch.axes;
    if (SharedBytes f = caliper_net::NetSender::encode_message(u)) frames.push_back(std::move(f));
    return frames;
}

SharedBytes encode_scene_classes(uint32_t sub, const std::string& view, const SceneClassesItem& item,
                                 bool state) {
    wire::SceneClasses m;
    m.sub = sub;
    m.view = view;
    m.seq = item.seq;
    m.stamp_ns = item.stamp_ns;
    m.classes = item.classes;
    m.is_static = item.is_static;
    m.state = state;
    return caliper_net::NetSender::encode_message(m);
}

SharedBytes encode_scene_clear(uint32_t sub, const std::string& view, const SceneClearItem& item, bool state,
                               bool reset) {
    wire::SceneClear m;
    m.sub = sub;
    m.view = view;
    m.seq = item.seq;
    m.stamp_ns = item.stamp_ns;
    m.path = item.path;
    m.recursive = item.recursive;
    m.is_static = item.is_static;
    m.state = state;
    m.reset = reset;
    return caliper_net::NetSender::encode_message(m);
}

void SceneSub::offer(const SceneBatchPtr& batch) {
    if (!piece_form && batch->part != CALIPER_NET_PART_CAMERA) return;
    WaitingBatch& waiting = batches[{batch->path, batch->part}];
    if (!waiting.batch) waiting.since = batch->seq;
    waiting.batch = batch;
}

void SceneSub::offer(const SceneTransformItem& item) { transforms[item.path] = item; }

void SceneSub::offer(const SceneClassesItem& item) { classes = item; }

void SceneSub::offer(const SceneClearItem& item) {
    erase_entries(batches,
                  [&](const auto& b) { return clear_removes(item, b.first.first, b.second.batch->is_static); });
    erase_entries(transforms, [&](const auto& t) { return clear_removes(item, t.first, t.second.is_static); });
    state.push_back(encode_scene_clear(sub, view, item, /*state=*/false));
}

bool SceneSub::waits() const {
    return !rest.empty() || !state.empty() || classes || !transforms.empty() || !batches.empty();
}

SharedBytes SceneSub::next(uint64_t now, uint64_t* next_split_version, uint64_t* due_ns) {
    const auto put_batch = [&](const SceneBatch& batch, bool is_state) {
        for (auto& f : encode_scene_batch(sub, view, batch, is_state, piece_form, next_split_version))
            rest.push_back(std::move(f));
    };
    for (;;) {
        while (!rest.empty()) {
            SharedBytes f = std::move(rest.front());
            rest.pop_front();
            if (f) return f;
        }
        if (!state.empty()) {
            const auto item = std::move(state.front());
            state.pop_front();
            if (const auto* batch = std::get_if<SceneBatchPtr>(&item)) put_batch(**batch, /*state=*/true);
            else rest.push_back(std::get<SharedBytes>(item));
            continue;
        }
        if (classes) {
            rest.push_back(encode_scene_classes(sub, view, *classes, /*state=*/false));
            classes.reset();
            continue;
        }
        if (!transforms.empty()) {
            rest.push_back(take_scene_transforms(sub, view, transforms, /*state=*/false));
            continue;
        }
        auto first = batches.end();
        for (auto it = batches.begin(); it != batches.end(); ++it) {
            const auto sent = last_sent_ns.find(it->first);
            if (it->first.second != CALIPER_NET_PART_CAMERA && sent != last_sent_ns.end() &&
                now - sent->second < interval_ns) {
                *due_ns = std::min(*due_ns, sent->second + interval_ns);
            } else if (first == batches.end() || it->second.since < first->second.since) {
                first = it;
            }
        }
        if (first == batches.end()) return nullptr;
        last_sent_ns[first->first] = now;
        put_batch(*first->second.batch, /*state=*/false);
        batches.erase(first);
    }
}

Json SceneRecord::info_json() const {
    Json o = Json::object();
    o.set("space", is_3d ? CALIPER_NET_SPACE_3D : CALIPER_NET_SPACE_2D);
    o.set("up", up);
    o.set("units", units);
    if (!view_camera.is_null()) o.set("view_camera", view_camera);
    return o;
}

Json SceneRecord::to_view_json(uint64_t id) const {
    Json o = Json::object();
    o.set("id", id);
    o.set("name", name);
    o.set("kind", int64_t(CALIPER_NET_KIND_SCENE));
    o.set("sources", Json::array());
    o.set("scene", info_json());
    return o;
}

bool SceneRecord::under_camera(const std::string& path) const {
    if (cameras.empty() || path.empty()) return false;
    size_t pos = 0;
    while ((pos = path.find('/', pos)) != std::string::npos) {
        if (cameras.count(path.substr(0, pos))) return true;
        ++pos;
    }
    return false;
}

int SceneRecord::dims_at(const std::string& path) const {
    return (!is_3d || under_camera(path)) ? 2 : 3;
}

void SceneRecord::admit_entity(const char* call, const std::string& path) {
    std::vector<std::string> added;
    for (std::string at = path; !entities.count(at);) {
        added.push_back(at);
        const size_t slash = at.rfind('/');
        at.resize(slash == std::string::npos ? 0 : slash);  // the root counts already
    }
    check_count(call, int64_t(entities.size() + added.size()), "entities with the root and each ancestor",
                CALIPER_NET_MAX_ENTITIES);
    entities.insert(added.begin(), added.end());
}

void SceneRecord::admit_batch(const EntityPart& key) {
    const auto& [path, part] = key;
    const bool known = part == CALIPER_NET_PART_CAMERA ? cameras.count(path) != 0
                                                       : static_batches.count(key) || held_batches.count(key);
    if (!known) {
        const auto live = std::count_if(held_batches.begin(), held_batches.end(),
                                        [&](const auto& b) { return !static_batches.count(b.first); });
        check_count(part.c_str(), int64_t(cameras.size() + static_batches.size()) + live + 1, "batches",
                    CALIPER_NET_MAX_BATCHES);
    }
    admit_entity(part.c_str(), path);
}

void SceneRecord::apply_clear(const SceneClearItem& c) {
    erase_entries(held_batches, [&](const auto& b) { return clear_removes(c, b.first.first, false); });
    erase_entries(static_batches, [&](const auto& b) { return clear_removes(c, b.first.first, true); });
    erase_entries(cameras, [&](const auto& b) { return clear_removes(c, b.first, b.second->is_static); });
    erase_entries(transforms, [&](const auto& t) { return clear_removes(c, t.first, t.second.is_static); });
}

void SceneRecord::offer_state(SceneSub& to, uint64_t stamp_ns) const {
    SceneClearItem rst;
    rst.path = "";
    rst.seq = seq;
    rst.stamp_ns = stamp_ns;
    rst.recursive = false;
    rst.is_static = false;
    to.state.push_back(encode_scene_clear(to.sub, name, rst, /*state=*/true, /*reset=*/true));

    if (classes) to.state.push_back(encode_scene_classes(to.sub, name, *classes, /*state=*/true));

    auto left = transforms;
    while (!left.empty()) to.state.push_back(take_scene_transforms(to.sub, name, left, /*state=*/true));

    std::map<EntityPart, SceneBatchPtr> merged = static_batches;
    for (const auto& [k, b] : held_batches) {
        SceneBatchPtr& newest = merged[k];
        if (!newest || newest->seq < b->seq) newest = b;
    }
    for (const auto& [p, b] : cameras) merged[{p, CALIPER_NET_PART_CAMERA}] = b;
    std::vector<SceneBatchPtr> batches;
    for (const auto& [k, b] : merged) batches.push_back(b);
    std::sort(batches.begin(), batches.end(), [](const SceneBatchPtr& a, const SceneBatchPtr& b) {
        if (a->path != b->path) return a->path < b->path;
        return part_order(a->part) < part_order(b->part);
    });
    to.state.insert(to.state.end(), batches.begin(), batches.end());
}

// ---- Checks of the arguments that read no value of a tensor ----------------------

void check_boxes(int dims, const TensorView& centers, const TensorView& half_sizes, const SceneBoxesOptions& opts) {
    if (centers.shape.size() != 2 || centers.shape[1] != dims)
        throw std::invalid_argument("scene.boxes: centers must be (N, D)");
    if (half_sizes.shape != centers.shape)
        throw std::invalid_argument("scene.boxes: half_sizes shape must match centers");
    const int64_t n = centers.shape[0];
    check_count("boxes", n, "centers", CALIPER_NET_MAX_BATCH_ITEMS);
    if (given(opts.rotations) && (opts.rotations->shape.size() != 2 || opts.rotations->shape[0] != n ||
                                  opts.rotations->shape[1] != 4))
        throw std::invalid_argument("scene.boxes: rotations must be (N, 4)");
    check_paint("boxes", opts.colors, std::nullopt, "", n);
    if (given(opts.class_ids) && opts.class_ids->numel() != n)
        throw std::invalid_argument("scene.boxes: class_ids length mismatch");
    check_labels("boxes", opts.labels);
    check_views({&centers, &half_sizes}, {&opts.rotations, &opts.colors, &opts.class_ids});
}

void check_points(int dims, const TensorView& positions, const ScenePointsOptions& opts) {
    if (positions.shape.size() != 2 || positions.shape[1] != dims)
        throw std::invalid_argument("scene.points: positions must be (N, D)");
    const int64_t n = positions.shape[0];
    check_count("points", n, "positions", CALIPER_NET_MAX_BATCH_POINTS);
    check_paint("points", opts.colors, opts.values, opts.cmap, n);
    if (given(opts.class_ids) && opts.class_ids->numel() != n)
        throw std::invalid_argument("scene.points: class_ids count mismatch");
    if (given(opts.radii) && opts.radii->numel() != n)
        throw std::invalid_argument("scene.points: radii count mismatch");
    check_labels("points", opts.labels);
    check_views({&positions}, {&opts.colors, &opts.values, &opts.class_ids, &opts.radii});
}

int64_t check_lines(int dims, const TensorView& positions, const SceneLinesOptions& opts) {
    if (positions.shape.size() != 2 || positions.shape[1] != dims)
        throw std::invalid_argument("scene.lines: positions must be (N, D)");
    const int64_t n = positions.shape[0];
    check_count("lines", n, "positions", CALIPER_NET_MAX_BATCH_POINTS);
    int64_t color_rows = n;
    if (opts.mode == CALIPER_NET_LINES_EDGES) {
        if (!opts.indices.has_value() || opts.indices->shape.size() != 2 || opts.indices->shape[1] != 2)
            throw std::invalid_argument("scene.lines(edges): requires (E, 2) indices");
        const int64_t e = opts.indices->shape[0];
        check_count("lines", e, "edges", CALIPER_NET_MAX_BATCH_POINTS);
        if (opts.color_per == CALIPER_NET_COLOR_PER_EDGE) color_rows = e;
    } else if (opts.mode == CALIPER_NET_LINES_STRIPS) {
        if (!given(opts.strip_lengths))
            throw std::invalid_argument("scene.lines(strips): requires strip_lengths");
        const int64_t s = opts.strip_lengths->numel();
        check_count("lines", s, "strips", CALIPER_NET_MAX_BATCH_ITEMS);
        if (opts.color_per == CALIPER_NET_COLOR_PER_STRIP) color_rows = s;
    } else if (n % 2 != 0) {
        throw std::invalid_argument("scene.lines(segments): requires even vertex count");
    }
    check_paint("lines", opts.colors, opts.values, opts.cmap, color_rows);
    check_views({&positions}, {&opts.strip_lengths, &opts.indices, &opts.colors, &opts.values});
    return color_rows;
}

void check_arrows(int dims, const TensorView& origins, const TensorView& vectors, const SceneArrowsOptions& opts) {
    if (origins.shape.size() != 2 || origins.shape[1] != dims)
        throw std::invalid_argument("scene.arrows: origins must be (N, D)");
    if (vectors.shape != origins.shape)
        throw std::invalid_argument("scene.arrows: vectors shape must match origins");
    const int64_t n = origins.shape[0];
    check_count("arrows", n, "origins", CALIPER_NET_MAX_BATCH_ITEMS);
    check_paint("arrows", opts.colors, opts.values, opts.cmap, n);
    check_views({&origins, &vectors}, {&opts.colors, &opts.values});
}

void check_mesh(int dims, const TensorView& positions, const SceneMeshOptions& opts) {
    if (positions.shape.size() != 2 || positions.shape[1] != dims)
        throw std::invalid_argument("scene.mesh: positions must be (N, D)");
    const int64_t n = positions.shape[0];
    check_count("mesh", n, "positions", CALIPER_NET_MAX_BATCH_POINTS);
    check_paint("mesh", opts.colors, opts.values, opts.cmap, n);
    const bool has_uvs = given(opts.uvs);
    if (has_uvs != given(opts.texture))
        throw std::invalid_argument("scene.mesh: uvs and texture must be provided together");
    if (has_uvs && (given(opts.colors) || given(opts.values)))
        throw std::invalid_argument("scene.mesh: texture/uvs are mutually exclusive with colors/values");
    if (given(opts.normals) &&
        (opts.normals->shape.size() != 2 || opts.normals->shape[0] != n || opts.normals->shape[1] != 3))
        throw std::invalid_argument("scene.mesh: normals must have shape (V, 3)");
    if (has_uvs && (opts.uvs->shape.size() != 2 || opts.uvs->shape[0] != n || opts.uvs->shape[1] != 2))
        throw std::invalid_argument("scene.mesh: uvs must have shape (V, 2)");
    if (has_uvs) {
        const ImageForm form = image_form(*opts.texture, /*allow_gray=*/false);
        check_side("mesh", form.height, form.width);
    }
    if (given(opts.indices)) {
        const auto& is = opts.indices->shape;
        const bool ok_2d = (is.size() == 2 && is[1] == 3);
        const bool ok_1d = (is.size() == 1 && (is[0] % 3) == 0);
        if (!ok_2d && !ok_1d)
            throw std::invalid_argument("scene.mesh: indices must have shape (T, 3) or 1-D length divisible by 3");
        check_count("mesh", opts.indices->numel() / 3, "triangles", CALIPER_NET_MAX_BATCH_POINTS);
    } else if ((n % 3) != 0) {
        throw std::invalid_argument("scene.mesh: unindexed vertex count must be a multiple of 3");
    }
    check_views({&positions}, {&opts.indices, &opts.normals, &opts.colors, &opts.values, &opts.uvs, &opts.texture});
}

ImageForm check_image(const TensorView& pixels) {
    const ImageForm form = image_form(pixels, /*allow_gray=*/true);
    check_side("image", form.height, form.width);
    check_views({&pixels}, {});
    return form;
}

void check_depth(const TensorView& pixels, const SceneDepthOptions& opts) {
    if (pixels.shape.size() != 2) throw std::invalid_argument("scene.depth: expected (H, W)");
    check_side("depth", pixels.shape[0], pixels.shape[1]);
    colormap_index(opts.cmap);  // throws for an unknown name
    check_views({&pixels}, {});
}

void check_segmentation(const TensorView& pixels) {
    if (pixels.shape.size() != 2) throw std::invalid_argument("scene.segmentation: expected (H, W)");
    check_side("segmentation", pixels.shape[0], pixels.shape[1]);
    check_views({&pixels}, {});
}

void check_camera(const SceneCameraOptions& opts) {
    if (opts.fx <= 0 || opts.fy <= 0 || opts.width < 1 || opts.height < 1)
        throw std::invalid_argument("scene.camera: fx, fy, width, height must be positive");
    check_side("camera", opts.height, opts.width);
}

// ---- Exact binary packers matching sdk/python/caliper/_scene_pieces.py ----------

SceneBatch build_boxes_batch(const std::string& scene, const std::string& path, int dims,
                             const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                             const TensorView& centers_cpu, const TensorView& half_sizes_cpu,
                             const SceneBoxesOptions& opts) {
    check_boxes(dims, centers_cpu, half_sizes_cpu, opts);
    const int64_t n = centers_cpu.shape[0];
    std::vector<float> centers = copy_to_f32(centers_cpu);
    std::vector<float> halves = copy_to_f32(half_sizes_cpu);

    std::vector<uint32_t> out(static_cast<size_t>(n * 16), 0);
    std::vector<float> rots;
    const bool has_rots = given(opts.rotations);
    if (has_rots) rots = copy_to_f32(*opts.rotations);
    std::vector<uint32_t> cols;
    const bool has_cols = given(opts.colors);
    if (has_cols) cols = extract_colors_rgba(*opts.colors, n);
    std::vector<int32_t> cids;
    const bool has_cids = given(opts.class_ids);
    if (has_cids) cids = copy_to_i32(*opts.class_ids);

    bool any_alpha = false;
    for (int64_t i = 0; i < n; ++i) {
        uint32_t* row = out.data() + static_cast<size_t>(i * 16);
        for (int k = 0; k < dims; ++k) {
            row[k] = f32_bits(centers[static_cast<size_t>(i * dims + k)]);
            row[4 + k] = f32_bits(halves[static_cast<size_t>(i * dims + k)]);
        }
        row[3] = f32_bits(static_cast<float>(dims));
        row[11] = f32_bits(1.0f);
        if (has_rots) {
            for (int k = 0; k < 4; ++k) row[8 + k] = f32_bits(rots[static_cast<size_t>(i * 4 + k)]);
        }
        if (has_cols) {
            row[12] = cols[static_cast<size_t>(i)];
            if ((row[12] >> 24) < 255) any_alpha = true;
        }
        row[14] = static_cast<uint32_t>(i);
        row[15] = 0xFFFFFFFFu;
    }
    if (n > 0 && any_alpha) out[7] = f32_bits(1.0f);

    SceneBatch b;
    b.scene = scene;
    b.path = path;
    b.part = CALIPER_NET_PART_BOXES;
    b.piece = "boxes";
    b.program_id = program_id;
    b.seq = seq;
    b.stamp_ns = stamp_ns;
    b.step = step;
    b.is_static = opts.is_static;
    b.params.set("fill", opts.fill);
    if (opts.color.has_value()) set_rgba_param(b.params, *opts.color);
    if (opts.width.has_value()) b.params.set("width", *opts.width);
    set_labels_param(b.params, opts.labels);
    set_bbox_stats(b.params, centers, n, dims, nullptr);

    b.names = {"centers", "half_sizes"};
    if (has_rots) b.names.push_back("rotations");
    if (has_cols) b.names.push_back("colors");
    if (has_cids) b.names.push_back("class_ids");

    b.resources.push_back(make_u32_resource("boxes", out, 64));
    b.resources.push_back(make_raw_resource("names", nullptr, 0, 64));
    if (has_cids) b.resources.push_back(make_raw_resource("source_class_ids", cids.data(), cids.size() * 4, 4));
    return b;
}

SceneBatch build_points_batch(const std::string& scene, const std::string& path, int dims,
                              const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                              const TensorView& positions_cpu, const ScenePointsOptions& opts) {
    check_points(dims, positions_cpu, opts);
    const int64_t count = positions_cpu.shape[0];
    std::vector<float> pos = copy_to_f32(positions_cpu);

    const bool has_cols = given(opts.colors);
    const bool has_vals = given(opts.values);
    const bool has_cids = given(opts.class_ids);
    const bool has_radii = given(opts.radii);

    std::vector<uint32_t> cols;
    if (has_cols) cols = extract_colors_rgba(*opts.colors, count);
    std::vector<float> vals;
    if (has_vals) vals = copy_to_f32(*opts.values);
    std::vector<int32_t> cids;
    if (has_cids) cids = copy_to_i32(*opts.class_ids);
    std::vector<float> radii;
    if (has_radii) radii = copy_to_f32(*opts.radii);
    const int64_t n = std::min<int64_t>(count, CALIPER_NET_DEFAULT_MAX_POINTS);
    keep_items(pos, dims, count, n);
    keep_items(cols, 1, count, n);
    keep_items(vals, 1, count, n);
    keep_items(cids, 1, count, n);
    keep_items(radii, 1, count, n);

    const float def_r = static_cast<float>(opts.radius.value_or(1.0));
    std::vector<uint32_t> out(static_cast<size_t>(n * (kPointStride / 4)), 0);
    for (int64_t i = 0; i < n; ++i) {
        uint32_t* row = out.data() + static_cast<size_t>(i * 8);
        for (int k = 0; k < dims; ++k) row[k] = f32_bits(pos[static_cast<size_t>(i * dims + k)]);
        row[3] = f32_bits(has_radii ? radii[static_cast<size_t>(i)] : def_r);
        if (has_cols) row[4] = cols[static_cast<size_t>(i)];
        else if (has_vals) row[4] = f32_bits(vals[static_cast<size_t>(i)]);
        else if (has_cids) row[4] = static_cast<uint32_t>(cids[static_cast<size_t>(i)]);
        else row[4] = kNanBits;
        row[5] = static_cast<uint32_t>(i);
    }

    SceneBatch b;
    b.scene = scene;
    b.path = path;
    b.part = CALIPER_NET_PART_POINTS;
    b.piece = "points";
    b.program_id = program_id;
    b.seq = seq;
    b.stamp_ns = stamp_ns;
    b.step = step;
    b.is_static = opts.is_static;
    if (opts.color.has_value()) set_rgba_param(b.params, *opts.color);
    if (opts.radius.has_value()) b.params.set("radius", *opts.radius);
    set_labels_param(b.params, opts.labels);
    if (has_vals) set_color_range_params(b.params, opts.cmap, opts.vmin, opts.vmax);
    set_bbox_stats(b.params, pos, n, dims, has_vals ? &vals : nullptr);
    b.axes = kept_axes("point", count, n);

    b.names = {"positions"};
    if (has_cols) b.names.push_back("colors");
    if (has_vals) b.names.push_back("values");
    if (has_cids) b.names.push_back("class_ids");
    if (has_radii) b.names.push_back("radii");

    b.resources.push_back(make_u32_resource("points", out, kPointStride));
    if (has_cids && (has_cols || has_vals))
        b.resources.push_back(make_raw_resource("source_class_ids", cids.data(), cids.size() * 4, 4));
    return b;
}

SceneBatch build_lines_batch(const std::string& scene, const std::string& path, int dims,
                             const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                             const TensorView& positions_cpu, const SceneLinesOptions& opts) {
    const int64_t color_rows = check_lines(dims, positions_cpu, opts);
    int64_t n = positions_cpu.shape[0];
    std::vector<float> pos = copy_to_f32(positions_cpu);

    const std::string mode = opts.mode.empty() ? CALIPER_NET_LINES_SEGMENTS : opts.mode;
    std::vector<int32_t> strip_lens;
    std::vector<int32_t> indices;
    std::vector<std::pair<uint32_t, uint32_t>> seg_ids;
    std::vector<bool> keep;
    std::vector<std::pair<uint32_t, uint32_t>> color_ids;
    int64_t count = 0, size = 0;  // the segments of the call and the ones that the budget keeps

    if (mode == CALIPER_NET_LINES_EDGES) {
        const int64_t e = opts.indices->shape[0];
        indices = copy_to_i32(*opts.indices);
        const bool per_edge = opts.color_per == CALIPER_NET_COLOR_PER_EDGE;
        const int64_t drawn = n > 0 ? e : 0;  // without a vertex an edge has no segment
        for (int64_t i = 0; i < drawn; ++i) {
            const uint32_t a = clamped_vertex(indices[2 * i], n);
            const uint32_t b = clamped_vertex(indices[2 * i + 1], n);
            seg_ids.push_back({a, b});
            keep.push_back(true);
            color_ids.push_back(per_edge ? std::pair<uint32_t, uint32_t>{uint32_t(i), uint32_t(i)}
                                         : std::pair<uint32_t, uint32_t>{a, b});
        }
    } else if (mode == CALIPER_NET_LINES_STRIPS) {
        strip_lens = copy_to_i32(*opts.strip_lengths);
        int64_t total = 0;
        std::vector<int64_t> ends;
        std::vector<uint32_t> strip_of;
        for (size_t s = 0; s < strip_lens.size(); ++s) {
            if (strip_lens[s] < 1) throw std::invalid_argument("scene.lines: strip length must be >= 1");
            total += strip_lens[s];
            ends.push_back(total);
            for (int32_t k = 0; k < strip_lens[s]; ++k) strip_of.push_back(static_cast<uint32_t>(s));
        }
        if (total != n) throw std::invalid_argument("scene.lines: strip lengths do not sum to vertex count");
        const bool per_strip = opts.color_per == CALIPER_NET_COLOR_PER_STRIP;
        size_t end_i = 0;
        for (int64_t i = 0; i + 1 < n; ++i) {
            while (end_i < ends.size() && ends[end_i] < i + 1) ++end_i;
            const bool is_end = (end_i < ends.size() && ends[end_i] == i + 1);
            seg_ids.push_back({uint32_t(i), uint32_t(i + 1)});
            keep.push_back(!is_end);
            color_ids.push_back(per_strip ? std::pair<uint32_t, uint32_t>{strip_of[i], strip_of[i]}
                                          : std::pair<uint32_t, uint32_t>{uint32_t(i), uint32_t(i + 1)});
        }
    } else {
        count = n / 2;
        size = std::min<int64_t>(count, CALIPER_NET_SCENE_DEFAULT_MAX_ITEMS);
        n = size * 2;
        keep_items(pos, 2 * dims, count, size);
        for (int64_t i = 0; i < n; i += 2) {
            seg_ids.push_back({uint32_t(i), uint32_t(i + 1)});
            keep.push_back(true);
            color_ids.push_back({uint32_t(i), uint32_t(i + 1)});
        }
    }

    const bool has_cols = given(opts.colors);
    const bool has_vals = given(opts.values);
    std::vector<uint32_t> bits;
    std::vector<float> vals;
    if (has_cols) {
        bits = extract_colors_rgba(*opts.colors, color_rows);
        keep_items(bits, 2, count, size);
    } else if (has_vals) {
        vals = copy_to_f32(*opts.values);
        keep_items(vals, 2, count, size);
        bits.resize(vals.size());
        for (size_t i = 0; i < vals.size(); ++i) bits[i] = f32_bits(vals[i]);
    } else {
        bits = {kNanBits};
    }

    const size_t nsegs = seg_ids.size();
    std::vector<uint32_t> segments(nsegs * 8, 0);
    std::vector<uint32_t> picks(nsegs * 2, 0);
    for (size_t i = 0; i < nsegs; ++i) {
        const uint32_t a = seg_ids[i].first;
        const uint32_t b_id = seg_ids[i].second;
        uint32_t* seg = segments.data() + i * 8;
        for (int k = 0; k < dims; ++k) {
            seg[k] = f32_bits(pos[static_cast<size_t>(a * dims + k)]);
            seg[4 + k] = f32_bits(pos[static_cast<size_t>(b_id * dims + k)]);
        }
        seg[3] = (bits.size() == 1) ? bits[0] : bits[color_ids[i].first];
        seg[7] = (bits.size() == 1) ? bits[0] : bits[color_ids[i].second];
        picks[i * 2 + 0] = a;
        picks[i * 2 + 1] = keep[i] ? b_id : 0xFFFFFFFFu;
    }

    SceneBatch b;
    b.scene = scene;
    b.path = path;
    b.part = CALIPER_NET_PART_LINES;
    b.piece = "lines";
    b.program_id = program_id;
    b.seq = seq;
    b.stamp_ns = stamp_ns;
    b.step = step;
    b.is_static = opts.is_static;
    b.params.set("mode", mode);
    if (!opts.color_per.empty()) b.params.set("color_per", opts.color_per);
    if (opts.color.has_value()) set_rgba_param(b.params, *opts.color);
    if (opts.width.has_value()) b.params.set("width", *opts.width);
    if (has_vals) set_color_range_params(b.params, opts.cmap, opts.vmin, opts.vmax);
    set_bbox_stats(b.params, pos, n, dims, has_vals ? &vals : nullptr);
    b.axes = kept_axes("segment", count, size);

    b.names = {"positions"};
    if (!strip_lens.empty()) b.names.push_back("strip_lengths");
    if (!indices.empty()) b.names.push_back("indices");
    if (has_cols) b.names.push_back("colors");
    if (has_vals) b.names.push_back("values");

    b.resources.push_back(make_u32_resource("segments", segments, 32));
    b.resources.push_back(make_u32_resource("picks", picks, 8));
    b.resources.push_back(make_info_resource(bits));
    b.resources.push_back(make_raw_resource("source_positions", pos.data(), pos.size() * 4, uint32_t(dims * 4)));
    if (!strip_lens.empty())
        b.resources.push_back(make_raw_resource("source_strip_lengths", strip_lens.data(), strip_lens.size() * 4, 4));
    if (!indices.empty())
        b.resources.push_back(make_raw_resource("source_indices", indices.data(), indices.size() * 4, 8));
    if (has_cols) {
        auto u8c = rgba_u32_to_u8(bits);
        b.resources.push_back(make_raw_resource("source_colors", u8c.data(), u8c.size(), 4));
    }
    if (has_vals)
        b.resources.push_back(make_raw_resource("source_values", vals.data(), vals.size() * 4, 4));
    return b;
}

SceneBatch build_arrows_batch(const std::string& scene, const std::string& path, int dims,
                              const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                              const TensorView& origins_cpu, const TensorView& vectors_cpu,
                              const SceneArrowsOptions& opts) {
    check_arrows(dims, origins_cpu, vectors_cpu, opts);
    const int64_t n = origins_cpu.shape[0];
    std::vector<float> orig = copy_to_f32(origins_cpu);
    std::vector<float> vecs = copy_to_f32(vectors_cpu);

    const bool has_cols = given(opts.colors);
    const bool has_vals = given(opts.values);
    std::vector<uint32_t> bits;
    std::vector<float> vals;
    if (has_cols) {
        bits = extract_colors_rgba(*opts.colors, n);
    } else if (has_vals) {
        vals = copy_to_f32(*opts.values);
        bits.resize(vals.size());
        for (size_t i = 0; i < vals.size(); ++i) bits[i] = f32_bits(vals[i]);
    } else {
        bits = {kNanBits};
    }

    std::vector<uint32_t> out(static_cast<size_t>(n * 8), 0);
    for (int64_t i = 0; i < n; ++i) {
        uint32_t* row = out.data() + static_cast<size_t>(i * 8);
        for (int k = 0; k < dims; ++k) {
            row[k] = f32_bits(orig[static_cast<size_t>(i * dims + k)]);
            row[4 + k] = f32_bits(vecs[static_cast<size_t>(i * dims + k)]);
        }
        row[3] = (bits.size() == 1) ? bits[0] : bits[static_cast<size_t>(i)];
        row[7] = static_cast<uint32_t>(i);
    }

    SceneBatch b;
    b.scene = scene;
    b.path = path;
    b.part = CALIPER_NET_PART_ARROWS;
    b.piece = "arrows";
    b.program_id = program_id;
    b.seq = seq;
    b.stamp_ns = stamp_ns;
    b.step = step;
    b.is_static = opts.is_static;
    if (opts.color.has_value()) set_rgba_param(b.params, *opts.color);
    if (opts.width.has_value()) b.params.set("width", *opts.width);
    if (has_vals) set_color_range_params(b.params, opts.cmap, opts.vmin, opts.vmax);
    set_bbox_stats(b.params, orig, n, dims, has_vals ? &vals : nullptr);

    b.names = {"origins", "vectors"};
    if (has_cols) b.names.push_back("colors");
    if (has_vals) b.names.push_back("values");
    b.resources.push_back(make_u32_resource("arrows", out, 32));
    b.resources.push_back(make_info_resource(bits));
    return b;
}

SceneBatch build_mesh_batch(const std::string& scene, const std::string& path, int dims,
                            const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                            const TensorView& positions_cpu, const SceneMeshOptions& opts) {
    check_mesh(dims, positions_cpu, opts);
    const int64_t n = positions_cpu.shape[0];
    std::vector<float> pos = copy_to_f32(positions_cpu);

    const bool has_idx = given(opts.indices);
    const bool has_norm = given(opts.normals);
    const bool has_cols = given(opts.colors);
    const bool has_vals = given(opts.values);
    const bool has_uvs = given(opts.uvs);
    const bool has_tex = given(opts.texture);

    std::vector<float> normals = has_norm ? copy_to_f32(*opts.normals) : std::vector<float>{};
    std::vector<float> vals = has_vals ? copy_to_f32(*opts.values) : std::vector<float>{};
    std::vector<uint32_t> cols = has_cols ? extract_colors_rgba(*opts.colors, n) : std::vector<uint32_t>{};
    std::vector<float> uvs = has_uvs ? copy_to_f32(*opts.uvs) : std::vector<float>{};

    std::vector<uint32_t> vertices(static_cast<size_t>(n * 8), 0);
    std::vector<uint32_t> attributes(static_cast<size_t>(n * 3), 0);
    bool alpha = false;
    for (int64_t i = 0; i < n; ++i) {
        uint32_t* v = vertices.data() + static_cast<size_t>(i * 8);
        for (int k = 0; k < dims; ++k) v[k] = f32_bits(pos[static_cast<size_t>(i * dims + k)]);
        v[3] = has_vals ? f32_bits(vals[static_cast<size_t>(i)]) : kNanBits;
        if (has_norm) {
            for (int k = 0; k < 3; ++k) v[4 + k] = f32_bits(normals[static_cast<size_t>(i * 3 + k)]);
        }
        if (has_cols) {
            v[7] = cols[static_cast<size_t>(i)];
            if ((v[7] >> 24) < 255) alpha = true;
        }
        uint32_t* attr = attributes.data() + static_cast<size_t>(i * 3);
        attr[0] = static_cast<uint32_t>(i);
        if (has_uvs) {
            attr[1] = f32_bits(uvs[static_cast<size_t>(i * 2 + 0)]);
            attr[2] = f32_bits(uvs[static_cast<size_t>(i * 2 + 1)]);
        }
    }

    PackedResource tex_res;
    tex_res.id = "tex";
    tex_res.stride = 4;
    if (has_tex) {
        PreparedSnapshot img = prepare_image_rgba(*opts.texture, /*allow_gray=*/false, /*raw=*/false);
        const uint32_t h = static_cast<uint32_t>(img.shape[0]);
        const uint32_t w = static_cast<uint32_t>(img.shape[1]);
        tex_res.bytes = std::move(img.data);
        tex_res.count = w * h;
        tex_res.width = w;
        tex_res.height = h;
        for (size_t k = 3; k < tex_res.bytes.size(); k += 4)
            if (tex_res.bytes[k] < 255) alpha = true;
    }

    std::vector<uint32_t> faces;
    if (has_idx) {
        std::vector<int32_t> raw_idx = copy_to_i32(*opts.indices);
        faces.resize(raw_idx.size());
        for (size_t i = 0; i < raw_idx.size(); ++i) faces[i] = clamped_vertex(raw_idx[i], n);
    } else {
        faces.resize(static_cast<size_t>(n));
        for (int64_t i = 0; i < n; ++i) faces[static_cast<size_t>(i)] = static_cast<uint32_t>(i);
    }
    std::vector<uint32_t> info = {alpha ? 1u : 0u};

    SceneBatch b;
    b.scene = scene;
    b.path = path;
    b.part = CALIPER_NET_PART_MESH;
    b.piece = "mesh";
    b.program_id = program_id;
    b.seq = seq;
    b.stamp_ns = stamp_ns;
    b.step = step;
    b.is_static = opts.is_static;
    if (opts.color.has_value()) set_rgba_param(b.params, *opts.color);
    if (has_vals) set_color_range_params(b.params, opts.cmap, opts.vmin, opts.vmax);
    set_bbox_stats(b.params, pos, n, dims, has_vals ? &vals : nullptr);

    b.names = {"positions"};
    if (has_idx) b.names.push_back("indices");
    if (has_norm) b.names.push_back("normals");
    if (has_cols) b.names.push_back("colors");
    if (has_vals) b.names.push_back("values");
    if (has_uvs) b.names.push_back("uvs");
    if (has_tex) b.names.push_back("texture");

    b.resources.push_back(std::move(tex_res));
    b.resources.push_back(make_u32_resource("vertices", vertices, 32));
    b.resources.push_back(make_u32_resource("attributes", attributes, 12));
    b.resources.push_back(make_u32_resource("info", info, 4));
    b.resources.push_back(make_u32_resource("faces", faces, 4));
    return b;
}

SceneBatch build_image_batch(const std::string& scene, const std::string& path,
                             const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                             const TensorView& pixels_cpu, const SceneImageOptions& opts) {
    const ImageForm form = check_image(pixels_cpu);
    PreparedSnapshot img = prepare_image_rgba(pixels_cpu, /*allow_gray=*/true, /*raw=*/false);
    const uint32_t h = static_cast<uint32_t>(form.height);
    const uint32_t w = static_cast<uint32_t>(form.width);
    std::vector<uint8_t> rgba = std::move(img.data);

    std::vector<uint32_t> info(kInfoStride / 4, 0);
    info[0] = w;
    info[1] = h;
    info[2] = static_cast<uint32_t>(form.channels);
    info[3] = 0;
    for (int k = 0; k < 4; ++k) info[4 + 4 * k + k] = f32_bits(1.0f);

    PackedResource px;
    px.id = "pixels";
    px.count = w * h;
    px.stride = 4;
    px.width = w;
    px.height = h;
    px.bytes = std::move(rgba);

    SceneBatch b;
    b.scene = scene;
    b.path = path;
    b.part = CALIPER_NET_PART_IMAGE;
    b.piece = "image";
    b.program_id = program_id;
    b.seq = seq;
    b.stamp_ns = stamp_ns;
    b.step = step;
    b.is_static = opts.is_static;
    b.params.set("form", CALIPER_NET_FORM_COLOR);
    b.params.set("opacity", opts.opacity);
    b.names = {"pixels"};
    b.resources.push_back(std::move(px));
    b.resources.push_back(make_u32_resource("info", info, kInfoStride));
    return b;
}

SceneBatch build_depth_batch(const std::string& scene, const std::string& path,
                             const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                             const TensorView& pixels_cpu, const SceneDepthOptions& opts) {
    check_depth(pixels_cpu, opts);
    const uint32_t h = static_cast<uint32_t>(pixels_cpu.shape[0]);
    const uint32_t w = static_cast<uint32_t>(pixels_cpu.shape[1]);
    const float scale = static_cast<float>(
        opts.scale.value_or(pixels_cpu.dtype == DType::U16 ? 0.001 : 1.0));
    std::vector<float> px = copy_to_f32(pixels_cpu);
    float lo = std::numeric_limits<float>::infinity();
    float hi = -std::numeric_limits<float>::infinity();
    bool any = false;
    for (float& v : px) {
        v *= scale;
        if (std::isfinite(v) && v != 0.0f) {
            if (!any || v < lo) lo = v;
            if (!any || v > hi) hi = v;
            any = true;
        }
    }
    std::vector<uint32_t> info(24, 0);
    info[0] = w;
    info[1] = h;
    info[2] = 1;
    info[3] = 4;
    for (int k = 0; k < 4; ++k) info[4 + 4 * k + k] = f32_bits(1.0f);
    if (any) {
        info[20] = f32_bits(lo);
        info[21] = f32_bits(hi);
        info[22] = f32_bits(1.0f);
    }

    PackedResource px_res;
    px_res.id = "pixels";
    px_res.count = w * h;
    px_res.stride = 4;
    px_res.width = w;
    px_res.height = h;
    px_res.format = CALIPER_NET_TEXTURE_R32UINT;
    px_res.bytes.resize(px.size() * 4);
    if (!px.empty()) std::memcpy(px_res.bytes.data(), px.data(), px_res.bytes.size());

    SceneBatch b;
    b.scene = scene;
    b.path = path;
    b.part = CALIPER_NET_PART_IMAGE;
    b.piece = "depth";
    b.program_id = program_id;
    b.seq = seq;
    b.stamp_ns = stamp_ns;
    b.step = step;
    b.is_static = opts.is_static;
    b.params.set("form", CALIPER_NET_FORM_DEPTH);
    b.params.set("scale", 1.0);
    b.params.set("cloud", opts.cloud);
    set_color_range_params(b.params, opts.cmap, opts.vmin, opts.vmax);
    Json st = Json::array();
    st.push(any ? Json(double(lo)) : Json());
    st.push(any ? Json(double(hi)) : Json());
    b.params.set("stats", std::move(st));
    b.names = {"pixels"};
    b.resources.push_back(std::move(px_res));
    b.resources.push_back(make_u32_resource("info", info, 96));
    return b;
}

SceneBatch build_segmentation_batch(const std::string& scene, const std::string& path,
                                    const std::string& program_id, uint64_t seq, uint64_t stamp_ns,
                                    uint64_t step, const TensorView& pixels_cpu,
                                    const SceneSegmentationOptions& opts) {
    check_segmentation(pixels_cpu);
    const uint32_t h = static_cast<uint32_t>(pixels_cpu.shape[0]);
    const uint32_t w = static_cast<uint32_t>(pixels_cpu.shape[1]);
    std::vector<uint16_t> raw = copy_to_u16(pixels_cpu);
    std::vector<uint32_t> px_u32(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) px_u32[i] = static_cast<uint32_t>(raw[i]);

    // A u8 mask keeps its width. Each other mask holds the u16 class IDs of the conversion.
    const DType id_dtype = pixels_cpu.dtype == DType::U8 ? DType::U8 : DType::U16;
    std::vector<uint32_t> info(20, 0);
    info[0] = w;
    info[1] = h;
    info[2] = 1;
    info[3] = static_cast<uint32_t>(dtype_size(id_dtype));
    for (int k = 0; k < 4; ++k) info[4 + 4 * k + k] = f32_bits(1.0f);

    PackedResource px_res;
    px_res.id = "pixels";
    px_res.count = w * h;
    px_res.stride = 4;
    px_res.width = w;
    px_res.height = h;
    px_res.format = CALIPER_NET_TEXTURE_R32UINT;
    px_res.bytes.resize(px_u32.size() * 4);
    if (!px_u32.empty()) std::memcpy(px_res.bytes.data(), px_u32.data(), px_res.bytes.size());

    std::vector<uint32_t> palette(65536, 0);

    SceneBatch b;
    b.scene = scene;
    b.path = path;
    b.part = CALIPER_NET_PART_IMAGE;
    b.piece = "segmentation";
    b.program_id = program_id;
    b.seq = seq;
    b.stamp_ns = stamp_ns;
    b.step = step;
    b.is_static = opts.is_static;
    b.params.set("form", CALIPER_NET_FORM_SEGMENTATION);
    b.params.set("opacity", opts.opacity);
    b.names = {"pixels"};
    b.resources.push_back(std::move(px_res));
    b.resources.push_back(make_u32_resource("palette", palette, 4));
    b.resources.push_back(make_u32_resource("info", info, 80));
    return b;
}

SceneBatch build_camera_batch(const std::string& scene, const std::string& path, uint64_t seq,
                              uint64_t stamp_ns, uint64_t step, const SceneCameraOptions& opts) {
    check_camera(opts);
    SceneBatch b;
    b.scene = scene;
    b.path = path;
    b.part = CALIPER_NET_PART_CAMERA;
    b.seq = seq;
    b.stamp_ns = stamp_ns;
    b.step = step;
    b.is_static = opts.is_static;
    b.params.set("fx", opts.fx);
    b.params.set("fy", opts.fy);
    b.params.set("cx", opts.cx);
    b.params.set("cy", opts.cy);
    b.params.set("width", static_cast<int64_t>(opts.width));
    b.params.set("height", static_cast<int64_t>(opts.height));
    b.params.set("convention", opts.convention.empty() ? CALIPER_NET_CONVENTION_RDF : opts.convention);
    if (opts.plane_distance.has_value()) b.params.set("plane_distance", *opts.plane_distance);
    return b;
}

}  // namespace caliper::detail
