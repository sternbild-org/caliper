#pragma once
#include <caliper/embed.hpp>
#include <vector>

bool supply_views(caliper::embed::Core&, caliper::Session&, const caliper::TensorView&, int width, int height,
                  std::vector<float>& loss);
void release_views(caliper::embed::Core&);
