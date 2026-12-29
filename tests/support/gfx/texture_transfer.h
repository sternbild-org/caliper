// The texture fixture supplies the same bridge updates to the picture and transfer cases.
#pragma once

#include <cstdint>
#include <string>

namespace picture_test {

enum class TransferSource { Tensor, Allocation };

struct TextureTransfer {
    std::string name;
    std::string path;
    std::string expected_path;
    std::uint64_t copies;
    std::uint64_t bytes;
    std::uint64_t pixels;
    bool host_upload;
};

void each_texture_transfer(TransferSource source, void (*check)(const TextureTransfer&));

}  // namespace picture_test
