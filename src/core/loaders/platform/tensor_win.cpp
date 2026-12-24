// The range belongs to the storage object. No handle escapes on failure.
#include "core/loaders/tensor_storage.h"
#include "protocol/caliper_codes.gen.h"
#include <fstream>

namespace caliper_builder {

TensorData::Storage::~Storage() = default;

Error TensorData::Storage::read_range(const std::string& path, uint64_t offset, uint64_t nbytes,
                                      const uint8_t*& data) {
    // Windows reads the bytes instead of mapping them; the file and offset are kept.
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return Error(caliper_codes::kLoaderIo, "The file could not be opened.", path);
    }
    const uint64_t size = static_cast<uint64_t>(in.tellg());
    if (offset > size || nbytes > size - offset) {
        return Error(caliper_codes::kLoaderTruncated, "The file is shorter than the tensor it should hold.", path);
    }
    try {
        bytes.resize(static_cast<std::size_t>(nbytes));
    } catch (...) {
        return Error(caliper_codes::kTensorTooLarge, "Memory for the tensor could not be allocated.", path);
    }
    in.seekg(static_cast<std::streamoff>(offset));
    if (nbytes && !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(nbytes))) {
        return Error(caliper_codes::kLoaderIo, "The file could not be read.", path);
    }
    data = nbytes ? bytes.data() : nullptr;
    return {};
}

}  // namespace caliper_builder
