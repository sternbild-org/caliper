#pragma once

#include <filesystem>
#include <functional>

void with_open_stamp(const std::filesystem::path& stamp, const std::function<void()>& update);
