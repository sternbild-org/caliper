// The hidden Vulkan window must save the pixels of each numbered draw.
// Count the driver's transfer calls before and during the recording.
#include "support/gfx/backend.h"
#include "support/gpu_skip.h"
#include "support/test_temp.h"
#include "runtime/renderer/linux_vulkan.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <utility>

namespace {

struct Transfers {
    inline static Transfers* active = nullptr;
    VolkDeviceTable& vk;
    PFN_vkCreateBuffer create;
    PFN_vkCmdCopyImageToBuffer copy;
    int allocations = 0, copies = 0;

    explicit Transfers(VolkDeviceTable& table) : vk(table) {
        active = this;
        create = std::exchange(vk.vkCreateBuffer, count_buffer);
        copy = std::exchange(vk.vkCmdCopyImageToBuffer, count_copy);
    }
    ~Transfers() {
        vk.vkCreateBuffer = create;
        vk.vkCmdCopyImageToBuffer = copy;
        active = nullptr;
    }

    static VkResult count_buffer(VkDevice d, const VkBufferCreateInfo* info,
                                 const VkAllocationCallbacks* callbacks, VkBuffer* buffer) {
        if (info->usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT) ++active->allocations;
        return active->create(d, info, callbacks, buffer);
    }
    static void count_copy(VkCommandBuffer cmd, VkImage image, VkImageLayout layout, VkBuffer buffer,
                           uint32_t count, const VkBufferImageCopy* regions) {
        ++active->copies;
        active->copy(cmd, image, layout, buffer, count, regions);
    }
};

}  // namespace

TEST_CASE("gfx/Linux pen: consecutive submissions keep their own BGRA pixels") {
    if (!caliper_test::vulkan_available()) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    auto& renderer = dynamic_cast<caliper_host::LinuxVulkanRenderer&>(*caliper_test::new_vk_backend().renderer);
    const auto dir = caliper_test::unique_temp_path("pen");
    REQUIRE(std::filesystem::create_directory(dir));
    // The shared Vulkan fixture has a hidden 64 by 64 window.
    constexpr int side = 64;
    auto draw = [&](ImU32 color) {
        renderer.new_frame();
        REQUIRE(renderer.frame_waits().drawable);
        ImGui::GetBackgroundDrawList()->AddRectFilled({0, 0}, {side, side}, color);
        renderer.render(side, side);
    };
    {
        Transfers calls(renderer.device()->vk);
        draw(IM_COL32_WHITE);
        CHECK(calls.allocations == 0);
        CHECK(calls.copies == 0);
        renderer.trace_window_frame(17, (dir / "pen-17.bgra").string());
        draw(IM_COL32(255, 0, 0, 255));
        renderer.trace_window_frame(18, (dir / "pen-18.bgra").string());
        draw(IM_COL32(0, 0, 255, 255));
        CHECK(calls.allocations > 0);
        CHECK(calls.copies == 2);
    }
    // Shutdown drains the last submission and its file before the next renderer starts.
    caliper_test::new_vk_backend();
    auto check = [&](const char* name, std::array<unsigned char, 4> expected) {
        std::ifstream file(dir / name, std::ios::binary | std::ios::ate);
        REQUIRE(file.tellg() == side * side * 4);
        file.seekg((side * side / 2 + side / 2) * 4);
        std::array<unsigned char, 4> pixel{};
        REQUIRE(file.read(reinterpret_cast<char*>(pixel.data()), pixel.size()).good());
        CHECK(pixel == expected);
    };
    check("pen-17.bgra", {0, 0, 255, 255});
    check("pen-18.bgra", {255, 0, 0, 255});
    std::filesystem::remove_all(dir);
}
