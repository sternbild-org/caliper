// A batch ends after one readback. Metal must release the temporary objects of each submit
// before the next one, because the exhaustive sweep reads 64 MiB per range and chunk.
#pragma once

#include <functional>

namespace picture_test {

void with_pool(const std::function<void()>& batch);
double peak_mb();

}  // namespace picture_test
