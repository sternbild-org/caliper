#pragma once
// The entities of a scene panel in the blueprint runtime
// (design/instrument-interface.md, Scene Entities).
//
// A BlueprintScene holds the entity batches under "blueprint/" in one scene panel.
// The runtime updates each entity at most once per frame when its source,
// cursor or a reference in its chain changes.
//
// Threads: the frame thread only. Defined in blueprint_entities.cpp.
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <core/session/resolve.h>
#include <core/session/values.h>
#include <core/blueprint/blueprint.h>

namespace caliper_host {

class BlueprintScene {
public:
    BlueprintScene();
    ~BlueprintScene();
    BlueprintScene(const BlueprintScene&) = delete;
    BlueprintScene& operator=(const BlueprintScene&) = delete;

    // Writes the batches of the panel's entities from their resolved arrays
    // (PanelData::entities); an entity with an error shows nothing.
    void set_entities(const caliper_builder::blueprint::Panel& panel,
                      const caliper_builder::PanelData& data,
                      const caliper_builder::blueprint::Blueprint* blueprint = nullptr);
    // The pick fields of a hit on item `item` of the entity at `path`, or
    // empty when the path is not an entity of the panel.
    std::optional<caliper_builder::PickFields> pick_fields(const std::string& path, std::uint64_t item) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_host
