#include "audio_support.h"

void check_audio_transfer(caliper::Session& sess, const torch::Tensor& non_contig, const torch::Tensor&) {
    sess.enable_audio(true);
    CHECK(caliper::audio(sess, "torch_audio", non_contig, 48000));
}
