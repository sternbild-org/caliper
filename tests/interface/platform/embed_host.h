#pragma once

namespace caliper_test {
int save_stderr();
void restore_stderr(int descriptor);
extern const char* const kPlatformRenderer;
extern const char* const kNoFallbackNotice;
extern const char* const kGlAdvice;
}
