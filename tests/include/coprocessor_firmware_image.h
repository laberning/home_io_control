#pragma once
// Host-test stand-in for the header the co-processor update's build step generates: a minimal Bridle image of 4 bytes.
#include <cstddef>
#include <cstdint>

inline const uint8_t COPROCESSOR_FIRMWARE_IMAGE[] = {'B', 'R', 'I', 'M'};
inline constexpr size_t COPROCESSOR_FIRMWARE_IMAGE_SIZE = sizeof(COPROCESSOR_FIRMWARE_IMAGE);
inline constexpr const char *COPROCESSOR_FIRMWARE_IMAGE_VERSION = "0.0.0-test";
