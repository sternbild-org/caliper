#pragma once

#include <filesystem>

// Return the URI of the readable link, or an empty string on a host without the link fixture.
const char* make_resource_links(const std::filesystem::path& docs, const std::filesystem::path& sdk,
                                const std::filesystem::path& outside);
