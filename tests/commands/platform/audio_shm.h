#pragma once
// The Apple reader needs a Metal device. The Linux reader uses the host for audio.
#include <memory>
bool audio_reader_device(std::shared_ptr<void>& device);
