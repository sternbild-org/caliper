#pragma once
// The Apple reader needs a Metal device. The Linux reader uses the host for audio.
#include <memory>
std::shared_ptr<void> audio_reader_device();
