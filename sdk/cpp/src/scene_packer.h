#pragma once
// scene_packer.h: 3.2 library-piece binary packers and scene state/frame
// generation matching sdk/python/caliper/_scene_pieces.py and _net_scene.py.
#include "caliper/caliper.hpp"
#include "caliper/live_net.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "tensor_ops.h"

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace caliper::detail {

// Default 16-entry categorical palette (same order as caliper_scene::kPalette).
inline constexpr std::array<std::array<uint8_t, 4>, 16> kSceneDefaultPalette = {{
    {31, 119, 180, 255},  {255, 127, 14, 255},  {44, 160, 44, 255},   {214, 39, 40, 255},
    {148, 103, 189, 255}, {140, 86, 75, 255},   {227, 119, 194, 255}, {127, 127, 127, 255},
    {188, 189, 34, 255},  {23, 190, 207, 255},  {174, 199, 232, 255}, {255, 187, 120, 255},
    {152, 223, 138, 255}, {255, 152, 150, 255}, {197, 176, 213, 255}, {196, 156, 148, 255},
}};

struct PackedResource {
    std::string id;
    uint32_t count = 0;
    uint32_t stride = 4;
    std::vector<uint8_t> bytes;
    std::optional<uint32_t> width;
    std::optional<uint32_t> height;
    std::optional<std::string> format;   // e.g. "r32uint" for depth/segmentation
    std::optional<std::string> element;  // "u8" or "u16" for narrow buffers
    std::optional<uint32_t> elements;    // element count for narrow buffers
};

struct SceneBatch {
    std::string scene;
    std::string path;
    std::string part;             // points, lines, arrows, boxes, mesh, image, camera
    std::string piece;            // points, lines, arrows, boxes, mesh, image, depth, segmentation ("" for camera)
    std::string program_id;       // "scene.<n>" ("" for camera)
    uint64_t seq = 0;
    uint64_t stamp_ns = 0;
    uint64_t step = 0;
    bool is_static = false;
    caliper_net::Json params = caliper_net::Json::object();
    caliper_net::Json axes;                    // the payload axis of the items that the budget kept, or null
    std::vector<std::string> names;            // PART_SECTIONS subset present in batch
    std::vector<PackedResource> resources;     // packed piece resources (empty for camera)
};

using SceneBatchPtr = std::shared_ptr<const SceneBatch>;
using EntityPart = std::pair<std::string, std::string>;  // the path and the part of a batch

struct SceneTransformItem {
    std::string path;
    uint64_t seq = 0;
    uint64_t stamp_ns = 0;
    bool is_static = false;
    std::array<float, 16> matrix{};
};

struct SceneClassesItem {
    uint64_t seq = 0;
    uint64_t stamp_ns = 0;
    bool is_static = false;
    caliper_net::Json classes = caliper_net::Json::array();
};

struct SceneClearItem {
    std::string path;
    uint64_t seq = 0;
    uint64_t stamp_ns = 0;
    bool recursive = true;
    bool is_static = false;
};

// What one subscription to a scene has still to send. The rules are in the part Flow Control of
// docs/reference/wire-protocol-3-2.md, and SubQueue of caliper._net_scene is the same queue.
struct SceneSub {
    caliper_net::ConnId conn = 0;
    uint32_t sub = 0;
    std::string view;
    bool piece_form = false;
    uint64_t interval_ns = 0;  // between two updates of one entity part, from max_rate
    uint64_t last_turn = 0;    // the subscriptions of a connection take turns

    // Puts an item in the queue. A newer batch, transform or class table replaces the one that waits.
    void offer(const SceneBatchPtr& batch);
    void offer(const SceneTransformItem& item);
    void offer(const SceneClassesItem& item);
    void offer(const SceneClearItem& item);

    // Whether the rest of a batch waits. It goes before the frames of another subscription, which can use the same
    // program.
    bool in_batch() const { return !rest.empty(); }
    bool waits() const;
    // Takes the next frame out of the queue. Without one, *due_ns becomes the time of the first batch that waits for
    // its interval, when that time comes before *due_ns.
    caliper_net::SharedBytes next(uint64_t now, uint64_t* next_split_version, uint64_t* due_ns);

    struct WaitingBatch {
        uint64_t since = 0;  // the seq of the first batch that waited here
        SceneBatchPtr batch;
    };
    std::deque<caliper_net::SharedBytes> rest;                               // the frames of a batch in work
    std::deque<std::variant<caliper_net::SharedBytes, SceneBatchPtr>> state;  // the state of the scene, and the clears
    std::optional<SceneClassesItem> classes;
    std::map<std::string, SceneTransformItem> transforms;
    std::map<EntityPart, WaitingBatch> batches;
    std::map<EntityPart, uint64_t> last_sent_ns;
};

// Throws std::invalid_argument when a resource cannot hold the bytes of `res`.
void check_resource(const PackedResource& res);

// Encodes one PackedResource as 1 or more RESOURCE wire frames (splitting at 8 MiB).
std::vector<caliper_net::SharedBytes> encode_resource_frames(
    const std::string& program_id, const PackedResource& res, uint64_t step,
    uint64_t* next_split_version);

// Encodes a SceneBatch (its RESOURCE frames followed by piece-form SCENE_UPDATE,
// or metadata-only SCENE_UPDATE for cameras) for a specific subscription.
std::vector<caliper_net::SharedBytes> encode_scene_batch(
    uint32_t sub, const std::string& view, const SceneBatch& batch, bool state, bool piece_form,
    uint64_t* next_split_version);

// Encodes SCENE_CLASSES, SCENE_CLEAR.
caliper_net::SharedBytes encode_scene_classes(
    uint32_t sub, const std::string& view, const SceneClassesItem& item, bool state);
caliper_net::SharedBytes encode_scene_clear(
    uint32_t sub, const std::string& view, const SceneClearItem& item, bool state, bool reset = false);

// Scene state holder (one per named scene in a Session).
struct SceneRecord {
    std::string name;
    bool is_3d = true;
    std::string up = "+y";
    std::string units = "m";
    double rate_hz = kDefaultRateHz;
    caliper_net::Json view_camera;
    uint64_t seq = 0;

    // Retained state for late subscribers
    std::map<EntityPart, SceneBatchPtr> static_batches;
    std::map<EntityPart, SceneBatchPtr> held_batches;
    std::map<std::string, SceneBatchPtr> cameras;
    std::map<std::string, SceneTransformItem> transforms;
    std::optional<SceneClassesItem> classes;

    // The root, each path that a call named, and the ancestors of these paths. A clear gives none back.
    std::set<std::string> entities{""};

    // Active subscriptions
    std::vector<SceneSub> subs;

    caliper_net::Json info_json() const;
    caliper_net::Json to_view_json(uint64_t id) const;
    uint64_t next_seq() { return ++seq; }
    bool under_camera(const std::string& path) const;
    int dims_at(const std::string& path) const;
    // Counts an entity, or an entity with a batch of `part`. Throws std::invalid_argument above a maximum of the scene.
    void admit_entity(const char* call, const std::string& path);
    void admit_batch(const EntityPart& key);
    void apply_clear(const SceneClearItem& c);
    // Puts the state of the scene in the queue of a new subscription.
    void offer_state(SceneSub& to, uint64_t stamp_ns) const;
};

// The checks of the arguments of each scene call. They read no value of a tensor, thus a call runs them before its
// rate. Each packing helper runs them again on the CPU arrays that it reads. They throw std::invalid_argument.
void check_boxes(int dims, const TensorView& centers, const TensorView& half_sizes, const SceneBoxesOptions& opts);
void check_points(int dims, const TensorView& positions, const ScenePointsOptions& opts);
int64_t check_lines(int dims, const TensorView& positions, const SceneLinesOptions& opts);  // gives the color rows
void check_arrows(int dims, const TensorView& origins, const TensorView& vectors, const SceneArrowsOptions& opts);
void check_mesh(int dims, const TensorView& positions, const SceneMeshOptions& opts);
ImageForm check_image(const TensorView& pixels);
void check_depth(const TensorView& pixels, const SceneDepthOptions& opts);
void check_segmentation(const TensorView& pixels);
void check_camera(const SceneCameraOptions& opts);

// Packing helpers for each scene primitive (CPU TensorViews expected).
SceneBatch build_boxes_batch(const std::string& scene, const std::string& path, int dims,
                             const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                             const TensorView& centers_cpu, const TensorView& half_sizes_cpu,
                             const SceneBoxesOptions& opts);
SceneBatch build_points_batch(const std::string& scene, const std::string& path, int dims,
                              const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                              const TensorView& positions_cpu, const ScenePointsOptions& opts);
SceneBatch build_lines_batch(const std::string& scene, const std::string& path, int dims,
                             const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                             const TensorView& positions_cpu, const SceneLinesOptions& opts);
SceneBatch build_arrows_batch(const std::string& scene, const std::string& path, int dims,
                              const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                              const TensorView& origins_cpu, const TensorView& vectors_cpu,
                              const SceneArrowsOptions& opts);
SceneBatch build_mesh_batch(const std::string& scene, const std::string& path, int dims,
                            const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                            const TensorView& positions_cpu, const SceneMeshOptions& opts);
SceneBatch build_image_batch(const std::string& scene, const std::string& path,
                             const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                             const TensorView& pixels_cpu, const SceneImageOptions& opts);
SceneBatch build_depth_batch(const std::string& scene, const std::string& path,
                             const std::string& program_id, uint64_t seq, uint64_t stamp_ns, uint64_t step,
                             const TensorView& pixels_cpu, const SceneDepthOptions& opts);
SceneBatch build_segmentation_batch(const std::string& scene, const std::string& path,
                                    const std::string& program_id, uint64_t seq, uint64_t stamp_ns,
                                    uint64_t step, const TensorView& pixels_cpu,
                                    const SceneSegmentationOptions& opts);
SceneBatch build_camera_batch(const std::string& scene, const std::string& path, uint64_t seq,
                              uint64_t stamp_ns, uint64_t step, const SceneCameraOptions& opts);

}  // namespace caliper::detail
