// A raw source exposes tensor elements and image dimensions without a Luau copy.
// Any thread can read a complete source. The caller keeps its storage alive for each read.
// A missing slot or invalid image returns false. The draw backend owns the upload.
#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct ImTextureData;

namespace caliper_ui {

struct UiFrameInput;

enum class UiRawDType : std::uint8_t {
    u8,
    i8,
    u16,
    i16,
    u32,
    i32,
    u64,
    i64,
    f16,
    f32,
    f64,
    boolean,
};

// Zero-Luau-copy source view passed straight from host tensor/resource/table storage
// to C++ GPU view bindings without entering the Luau VM heap.
struct UiRawSource {
    std::string source_id;
    std::int64_t step = 0;
    std::uint64_t serial = 0;
    UiRawDType dtype = UiRawDType::f32;
    std::vector<std::int64_t> shape;
    const std::uint8_t* data = nullptr;
    std::size_t byte_len = 0;
    std::uint32_t row_stride = 0;
    std::vector<std::string> column_names;
    std::vector<std::uint32_t> field_offsets;
    std::vector<UiRawDType> field_dtypes;
    const nlohmann::json* table_rows = nullptr;
    // The lease of a texture that shows the source. A frame that draws it holds the lease too.
    std::shared_ptr<ImTextureData> external_texture;
    // A retained frame can outlive the provider. Both keep the source storage alive.
    std::shared_ptr<const void> owner;
};

using UiSourceResolver = std::function<bool(std::string_view slot, UiRawSource* out)>;

// Resolves a zero-Luau-copy raw source slot from UiFrameInput.
bool resolve_ui_raw_source(const UiFrameInput& input, std::string_view slot, UiRawSource* out);
std::size_t ui_raw_dtype_size(UiRawDType dtype);
bool ui_raw_dtype_is_float(UiRawDType dtype);
double ui_raw_read_scalar(const std::uint8_t* ptr, UiRawDType dtype);
bool parse_ui_source_image_dims(
    const UiRawSource& src,
    bool scalar_only,
    int* out_w,
    int* out_h,
    int* out_channels,
    bool* out_chw,
    std::string* out_err = nullptr,
    std::uint64_t* out_side = nullptr,
    std::uint64_t* out_texels = nullptr);

}  // namespace caliper_ui
