// Inspect a filter bank on the caller thread. The vector owns the samples.
// Return an error if the view does not describe the full contiguous buffer.
#include <caliper/caliper.hpp>

#include <iostream>
#include <vector>

int main() {
    std::vector<float> filters(32 * 3 * 3, 0.25f);
    auto view = caliper::TensorView::from_vector(filters, {32, 3, 3});
    std::cout << view.numel() << " filter coefficients\n";
    return view.data == filters.data() && view.is_contiguous() &&
           view.numel() == static_cast<int64_t>(filters.size()) ? 0 : 1;
}
