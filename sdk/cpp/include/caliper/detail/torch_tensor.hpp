// Tensor views retain their storage. The caller supplies a session on the
// producer thread. Invalid tensors raise an exception before publication.
#pragma once

#include <caliper/caliper.hpp>

#include <torch/torch.h>
#include <ATen/record_function.h>
namespace caliper::detail {
inline c10::Device torch_host() {
    // Use an explicit host target even when the caller changes the default device.
    for (const auto& row : devices)
        if (row.type == Device{}.type) return c10::Device(row.torch);
    throw std::logic_error("No host device in the registry");
}

// LibTorch can expose storage on backends that cannot export a capsule.
// Use the registered framework name without taking ownership of a DLPack tensor.
inline const DeviceDescriptor* torch_descriptor(const at::Tensor& tensor) {
    const auto name = c10::DeviceTypeName(tensor.device().type(), /*lower_case=*/true);
    for (const auto& row : devices)
        if (name == row.torch) return &row;
    return nullptr;
}
}  // namespace caliper::detail

#if __has_include(<caliper/detail/torch_submit.hpp>)
#  include <caliper/detail/torch_submit.hpp>
#endif
#if defined(__linux__)
#  include <caliper/detail/torch_stream.hpp>
#else
namespace caliper::detail {
// Only the Linux sender writes slots on a stream, and only its package holds the header.
inline void stage_on_stream(TensorView&, const at::Tensor&, DType) {}
}  // namespace caliper::detail
#endif

#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace caliper {

// ---- Tensor conversion by storage representation ---------------------

inline TensorView from_torch(const torch::Tensor& input) {
    at::DisableRecordFunctionGuard no_rf;
    if (!input.defined()) {
        throw std::invalid_argument("from_torch: tensor is undefined");
    }

    torch::Tensor t = input.detach();

    auto map_dtype = [](c10::ScalarType st, DType* out) -> bool {
        switch (st) {
            case c10::ScalarType::Float: *out = DType::F32; return true;
            case c10::ScalarType::Half: *out = DType::F16; return true;
            case c10::ScalarType::BFloat16: *out = DType::BF16; return true;
            case c10::ScalarType::Long: *out = DType::I64; return true;
            case c10::ScalarType::Int: *out = DType::I32; return true;
            case c10::ScalarType::Byte: *out = DType::U8; return true;
            case c10::ScalarType::UInt16: *out = DType::U16; return true;
            case c10::ScalarType::UInt32: *out = DType::U32; return true;
            default: return false;
        }
    };

    DType dt = DType::F32;
    if (!map_dtype(t.scalar_type(), &dt)) {
        if (t.is_floating_point()) {
            t = t.to(torch::kFloat32);
            dt = DType::F32;
        } else if (t.scalar_type() == c10::ScalarType::Bool) {
            t = t.to(torch::kUInt8);
            dt = DType::U8;
        } else {
            t = t.to(torch::kInt32);
            dt = DType::I32;
        }
    }

    std::vector<int64_t> shape(t.sizes().begin(), t.sizes().end());
    std::vector<int64_t> strides(t.strides().begin(), t.strides().end());

    const auto* row = detail::torch_descriptor(t);
    if (row && row->type == Device{}.type) {
        auto owner = std::make_shared<torch::Tensor>(t);
        TensorView tv = TensorView::from_cpu(owner->data_ptr(), dt, std::move(shape), std::move(strides), owner);
        return tv;
    }

    auto make_cpu_stage = [t]() -> TensorView {
        at::DisableRecordFunctionGuard inner_no_rf;
        return from_torch(t.to(detail::torch_host()).contiguous());
    };

    if (!row) return make_cpu_stage();
    // A buffer object represents the complete allocation. Its byte offset
    // travels separately. A device pointer already includes the view offset.
    if (row->object && !t.is_contiguous()) {
        t = t.contiguous();
        strides = t.strides().vec();
    }
    auto owner = std::make_shared<torch::Tensor>(t);
    TensorView tv;
    tv.dtype = dt;
    tv.shape = std::move(shape);
    tv.strides = std::move(strides);
    tv.device = Device{row->type, static_cast<int>(t.get_device())};
    tv.owner = owner;
    tv.to_cpu = std::move(make_cpu_stage);
    if (row->object) {
        tv.native_handle = const_cast<void*>(owner->storage().data());
        tv.byte_offset = static_cast<uint64_t>(owner->storage_offset()) * dtype_size(dt);
    } else {
        tv.native_handle = owner->data_ptr();
        detail::stage_on_stream(tv, t, dt);
    }
    return tv;
}

// ---- torch::Tensor overloads for Session and default_session() --------------

inline bool show(Session& s, const torch::Tensor& tensor, const std::string& name,
                 const ShowOptions& opts = {}) {
    return s.show(from_torch(tensor), name, opts);
}

inline bool show(const torch::Tensor& tensor, const std::string& name, const ShowOptions& opts = {}) {
    return show(default_session(), tensor, name, opts);
}

inline bool points(Session& s, const torch::Tensor& xyz, const std::string& name,
                   const PointsOptions& opts = {}) {
    return s.points(from_torch(xyz), name, opts);
}

inline bool points(const torch::Tensor& xyz, const std::string& name, const PointsOptions& opts = {}) {
    return points(default_session(), xyz, name, opts);
}

inline bool points(Session& s, const torch::Tensor& xyz, const torch::Tensor& aux_or_labels,
                   const std::string& name, const PointsOptions& opts = {}) {
    return s.points(from_torch(xyz), from_torch(aux_or_labels), name, opts);
}

inline bool points(const torch::Tensor& xyz, const torch::Tensor& aux_or_labels, const std::string& name,
                   const PointsOptions& opts = {}) {
    return points(default_session(), xyz, aux_or_labels, name, opts);
}

inline bool series(Session& s, const torch::Tensor& values, const std::string& name,
                   const SeriesOptions& opts = {}) {
    return s.series(from_torch(values), name, opts);
}

inline bool series(const torch::Tensor& values, const std::string& name, const SeriesOptions& opts = {}) {
    return series(default_session(), values, name, opts);
}

inline bool histogram(Session& s, const torch::Tensor& values, const std::string& name,
                      const HistogramOptions& opts = {}) {
    return s.histogram(from_torch(values), name, opts);
}

inline bool histogram(const torch::Tensor& values, const std::string& name,
                      const HistogramOptions& opts = {}) {
    return histogram(default_session(), values, name, opts);
}

inline bool audio(Session& s, const std::string& name, const torch::Tensor& samples, int sample_rate,
                  const AudioOptions& opts = {}) {
    if (name.empty() || name.size() > kViewNameMaxBytes || name.find("##") != std::string::npos ||
        name.find('\0') != std::string::npos) {
        throw std::invalid_argument("invalid audio view name: '" + name + "'");
    }
    if (sample_rate < kAudioMinSampleRateHz || sample_rate > kAudioMaxSampleRateHz) {
        throw std::invalid_argument("audio sample_rate must be between 8000 and 192000 Hz");
    }
    if (opts.rate_hz.has_value() && (!std::isfinite(*opts.rate_hz) || *opts.rate_hz < 0.0)) {
        throw std::invalid_argument("audio rate_hz must be finite and non-negative");
    }
    if (!samples.defined()) {
        throw std::invalid_argument("audio: tensor is undefined");
    }
    if (!samples.is_floating_point()) {
        throw std::invalid_argument("audio samples must use a floating-point dtype");
    }
    const int64_t ndim = samples.dim();
    int64_t frames = 0;
    int64_t channels = 0;
    if (ndim == 1) {
        frames = samples.size(0);
        channels = 1;
    } else if (ndim == 2) {
        frames = samples.size(0);
        channels = samples.size(1);
        if (frames <= 0 || channels <= 0) {
            throw std::invalid_argument("audio samples must have positive shape");
        }
        if (channels != 1 && channels != 2) {
            if ((frames == 1 || frames == 2) && channels > 2) {
                throw std::invalid_argument(
                    "audio samples use frames-first [frames, channels] layout; transpose channels-first "
                    "input before calling audio()");
            }
            throw std::invalid_argument("audio channels must be 1 (mono) or 2 (stereo)");
        }
    } else {
        throw std::invalid_argument("audio samples must be 1-D [frames] or 2-D [frames, channels]");
    }
    if (frames < 1) {
        throw std::invalid_argument("audio samples must contain at least one frame");
    }
    if (static_cast<uint64_t>(frames) > kAudioMaxFrames ||
        static_cast<uint64_t>(frames) * static_cast<uint64_t>(channels) * sizeof(float) > kAudioMaxBytes) {
        throw std::invalid_argument("audio payload exceeds maximum frame byte limit");
    }
    if (!s.audio_enabled()) {
        return false;
    }
    at::DisableRecordFunctionGuard no_rf;
    torch::Tensor t = samples.detach();
    if (t.scalar_type() != torch::kFloat32) {
        t = t.to(torch::kFloat32);
    }
    t = t.to(detail::torch_host());
    if (!t.is_contiguous()) {
        t = t.contiguous();
    }
    return s.audio(name, t.data_ptr<float>(), static_cast<size_t>(frames), static_cast<int>(channels),
                   sample_rate, opts);
}

inline bool audio(const std::string& name, const torch::Tensor& samples, int sample_rate,
                  const AudioOptions& opts = {}) {
    return audio(default_session(), name, samples, sample_rate, opts);
}

inline void publish(Session& s, const std::string& name, const torch::Tensor& tensor) {
    s.publish(name, from_torch(tensor));
}

inline void publish(const std::string& name, const torch::Tensor& tensor) {
    publish(default_session(), name, tensor);
}

}  // namespace caliper
