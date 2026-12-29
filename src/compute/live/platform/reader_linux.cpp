#include "compute/live/shared_source.h"
#include "compute/live/stream_slot.h"

namespace caliper_live {
namespace {

class StreamSource final : public ShmSource {
public:
    // The control, view table and CPU series must be readable without a GPU, so the host
    // adapter maps them. The stream adapter checks the caller's device when a read starts.
    StreamSource(std::unique_ptr<SessionConnection> connection, std::shared_ptr<void> control,
                 caliper::device::DeviceAdapter& streams)
        : ShmSource(std::move(connection), std::move(control), *caliper::device::find(CALIPER_DEV_CPU), {}, &streams) {}

    std::unique_ptr<Read> read_slot(uint64_t key, uint64_t after, void* stream,
                                    const StreamSubmit& submit, std::string* error) override {
        std::string reason;
        auto& message = error ? *error : reason;
        message.clear();
        if (!stream || !submit) {
            message = "A shared read requires an ordered stream and a callback.";
            return {};
        }
        StreamSlot slot;
        auto claim = claim_slot(key, after, &slot, &message);
        if (!claim) return {};
        // Publication already proves the write. The completion event protects
        // both the slot and the connection, even after the source closes.
        caliper::device::Segment segment{};
        segment.memory = slot.snapshot.memory;
        segment.memory.owner = std::move(claim);
        segment.data = segment.host_pointer = segment.memory.handle;
        segment.bytes = slot.segment_bytes;
        return control_.streams()->read(segment, {{}, stream, [&](const auto& input, void* queue) {
            slot.device = input.index;
            return submit(slot, queue);
        }, [admission = control_.admission()] { return admission->held(); }}, message);
    }

private:
    std::unique_ptr<StreamClaim> claim_slot(uint64_t key, uint64_t after_seq, StreamSlot* out, std::string* error) {
        auto fail = [&](const char* reason) -> std::unique_ptr<StreamClaim> {
            if (error) *error = reason;
            return {};
        };
        ViewMapping* m = find(key);
        if (!m || m->one_slot()) return fail("This view cannot supply a stream slot.");
        if (!control_.admitted()) return fail("The stream source lost its connection.");
        return m->claim_stream(control_.admission(), after_seq, out, error);
    }
};

}  // namespace

std::unique_ptr<Source> open_stream_source(std::unique_ptr<SessionConnection> connection, std::string* error) {
    auto* streams = caliper::device::select(caliper::device::Export::Stream, *error);
    if (!streams) return {};
    auto control = map_control(*connection, error);
    if (!control) return {};
    return std::make_unique<StreamSource>(std::move(connection), std::move(control), *streams);
}

}  // namespace caliper_live
