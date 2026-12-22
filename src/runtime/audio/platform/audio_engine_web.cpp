// The browser plays audio through the page host. Native playback requests
// have no device or playhead and report no activity.
#include "runtime/audio/audio_engine.h"

namespace caliper_audio {
struct AudioEngine::Impl {};
AudioEngine::AudioEngine() = default;
AudioEngine::~AudioEngine() = default;
bool AudioEngine::set_clip(std::shared_ptr<const AudioClipData>, bool) { return false; }
void AudioEngine::clear_clip() {}
bool AudioEngine::play() { return false; }
void AudioEngine::pause() {}
bool AudioEngine::seek(double) { return false; }
double AudioEngine::position() const { return 0.0; }
double AudioEngine::duration() const { return 0.0; }
std::pair<double, double> AudioEngine::position_and_duration() const { return {0.0, 0.0}; }
bool AudioEngine::playing() const noexcept { return false; }
bool AudioEngine::device_initialized() const { return false; }
std::uint32_t AudioEngine::device_sample_rate() const { return 0; }
std::uint64_t AudioEngine::callback_count() const noexcept { return 0; }
std::uint64_t AudioEngine::device_reopen_count() const { return 0; }
std::uint64_t AudioEngine::sanitized_non_finite_total() const noexcept { return 0; }
std::uint64_t AudioEngine::clamped_samples_total() const noexcept { return 0; }
std::size_t AudioEngine::retired_queue_size() const { return 0; }
void AudioEngine::shutdown() {}
}  // namespace caliper_audio
