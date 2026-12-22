#pragma once
#include <caliper/embed.hpp>

bool supply_views(caliper::embed::Core&, caliper::Session&, const caliper::TensorView&, int width, int height);
void release_views(caliper::embed::Core&);
