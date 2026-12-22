#pragma once
#define CALIPER_EXPORTABLE_POOL_CUDA 0
namespace caliper::adapters {
// ===========================================================================
// Fallback: the class exists everywhere so instrument code compiles, but the pool
// is never backed — ok() == false, use() is a no-op, to_bridge always declines.
// ===========================================================================
class ExportablePool {
public:
    class Scope { public: Scope() = default; };

    explicit ExportablePool(int /*device_index*/) {}

    bool                 ok() const       { return false; }
    const AllocRegistry& registry() const { return registry_; }
    Scope                use()            { return Scope{}; }
    std::optional<BridgeRef> to_bridge(caliper::Bridge& /*bridge*/,
                                       const at::Tensor& /*t*/) {
        return std::nullopt;
    }

private:
    AllocRegistry registry_;
};
}  // namespace caliper::adapters
