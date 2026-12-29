// The host owns the hidden GLFW window until the core releases the canvas.
#pragma once

#define GLFW_INCLUDE_NONE
#include "support/glfw_background.h"

#include <caliper/embed.hpp>
#include <cuda_runtime_api.h>
#include <doctest/doctest.h>

namespace embed_test {

class HiddenWindow {
public:
    HiddenWindow(int width, int height) {
        REQUIRE(caliper_test::glfw_init_in_background(caliper_test::TestWindow::Native));
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
        window_ = glfwCreateWindow(width, height, "Embed", nullptr, nullptr);
    }
    ~HiddenWindow() {
        if (window_) glfwDestroyWindow(window_);
        glfwTerminate();
    }
    HiddenWindow(const HiddenWindow&) = delete;
    HiddenWindow& operator=(const HiddenWindow&) = delete;

    void* native_view() const { return window_; }
    bool is_prohibited_and_invisible() const {
        return !glfwGetWindowAttrib(window_, GLFW_VISIBLE) && !glfwGetWindowAttrib(window_, GLFW_FOCUSED);
    }

private:
    GLFWwindow* window_ = nullptr;
};

inline bool device_available() {
    int count = 0;
    const auto status = cudaGetDeviceCount(&count);
    REQUIRE_MESSAGE((status == cudaSuccess || status == cudaErrorNoDevice), cudaGetErrorString(status));
    return count > 0;
}

inline caliper::TensorView window_tensor(const std::vector<uint8_t>& bytes, size_t offset, int height, int width) {
    void* buffer = nullptr;
    REQUIRE(cudaMalloc(&buffer, bytes.size()) == cudaSuccess);
    caliper::TensorView tensor;
    tensor.owner = std::shared_ptr<void>(buffer, cudaFree);
    REQUIRE(cudaMemcpy(buffer, bytes.data(), bytes.size(), cudaMemcpyHostToDevice) == cudaSuccess);
    tensor.data = buffer;
    tensor.device = caliper::Device::cuda();
    tensor.byte_offset = offset;
    tensor.dtype = caliper::DType::F32;
    tensor.shape = {height, width};
    return tensor;
}

}  // namespace embed_test
