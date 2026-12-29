#pragma once
// local_shm.h: the local live session of the sender, over the common producer in
// src/compute/live. It links no GPU or Cocoa/Foundation frameworks.
#include "caliper/caliper.hpp"
#include "tensor_ops.h"

#include <cstdint>
#include <memory>
#include <string>

namespace caliper::detail {

struct StreamReservation;
class LocalShmClient;

// One reserved slot of a CUDA view. The owner either starts the write or gives
// the slot back. A ticket that was never written gives its slot back.
class StreamTicket {
public:
    StreamTicket() = default;
    StreamTicket(StreamTicket&&) noexcept;
    StreamTicket& operator=(StreamTicket&&) noexcept;
    ~StreamTicket();

    explicit operator bool() const { return reservation_ != nullptr; }
    // Launch the write on the caller stream and replace the inputs with
    // immutable observations. Call it with no lock held. The completion worker
    // owns the reservation after the call, also when the call throws.
    void write(std::unique_ptr<StreamWrite> work, TensorView& cached, TensorView* aux);

private:
    friend class LocalShmClient;
    LocalShmClient* client_ = nullptr;
    std::shared_ptr<StreamReservation> reservation_;
};

class LocalShmClient {
public:
    LocalShmClient();
    ~LocalShmClient();

    LocalShmClient(const LocalShmClient&) = delete;
    LocalShmClient& operator=(const LocalShmClient&) = delete;

    void open(const LocalOptions& opts);
    void close();
    bool is_open() const;

    std::string session() const;
    std::string session_file() const;
    std::string data_dir() const;
    bool attached() const;

    static bool implicit_source(const OfferDesc& offer, const std::string& source);
    // Whether a stream on this device can write the slots of the open session. The
    // device must read pageable memory through the host page tables.
    bool stream_ready(Device device) const;
    // Let the calls of this thread to the device leave a graph capture of the host whole.
    static void permit_captures(Device device);
    // Reserve a slot of the exact segment of the view before any device work.
    // The reservation keeps the segment, the slot, the publish metadata, the
    // generation of this client and the view epoch of the session. The result
    // is empty when no slot is free. The segment then counts one drop, and the
    // client keeps no entry for the call.
    StreamTicket reserve(const std::string& name, const StreamPlan& plan, Device device, uint64_t stamp_ns,
                       uint64_t epoch);
    // Set the current epoch of a view. A reservation with another epoch is
    // never published.
    void set_view_epoch(const std::string& name, uint64_t epoch);
    bool publish_snapshot(const std::string& name, const PreparedSnapshot& snap, uint64_t stamp_ns);
    bool append_series(const std::string& name, const float* values, size_t count, uint64_t stamp_ns,
                       bool publish, std::optional<int64_t> step);
    void remove_view(const std::string& name);
    bool publish_audio_snapshot(const std::string& name, const PreparedSnapshot& snap, uint64_t stamp_ns,
                                uint32_t sample_rate);

private:
    friend class StreamTicket;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper::detail
