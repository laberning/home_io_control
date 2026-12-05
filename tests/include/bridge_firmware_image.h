#pragma once
// Host-test stand-in for the header the bridge update's build step generates: a minimal Bridle image of 4 bytes.
#include <cstddef>
#include <cstdint>

inline const uint8_t BRIDGE_FIRMWARE_IMAGE[] = {'B', 'R', 'I', 'M'};
inline constexpr size_t BRIDGE_FIRMWARE_IMAGE_SIZE = sizeof(BRIDGE_FIRMWARE_IMAGE);
inline constexpr const char *BRIDGE_FIRMWARE_IMAGE_VERSION = "0.0.0-test";
