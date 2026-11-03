#pragma once

#include <Arduino.h>
#include <pgmspace.h>

static constexpr uint16_t BMO_OLED_FRAME_BYTES = 128U * 64U / 8U;

struct BmoDeltaFrame {
  const uint8_t* patch;
  uint16_t patchSize;
};

// A patch contains repeated little-endian (skip, count, xor-bytes) records.
// It is bounded, stateless, and starts each decode from a known approved base.
inline bool bmoDecodeDeltaFrame(const uint8_t* base, const BmoDeltaFrame* source,
                                uint8_t* destination) {
  if (base == nullptr || source == nullptr || destination == nullptr) return false;
  memcpy_P(destination, base, BMO_OLED_FRAME_BYTES);

  BmoDeltaFrame descriptor{};
  memcpy_P(&descriptor, source, sizeof(descriptor));
  if (descriptor.patch == nullptr || descriptor.patchSize < 4) return false;

  uint16_t readOffset = 0;
  uint16_t writeOffset = 0;
  while (readOffset + 4 <= descriptor.patchSize) {
    const uint16_t skip = (uint16_t)pgm_read_byte(descriptor.patch + readOffset) |
                          ((uint16_t)pgm_read_byte(descriptor.patch + readOffset + 1) << 8);
    const uint16_t count = (uint16_t)pgm_read_byte(descriptor.patch + readOffset + 2) |
                           ((uint16_t)pgm_read_byte(descriptor.patch + readOffset + 3) << 8);
    readOffset += 4;
    if ((uint32_t)writeOffset + skip > BMO_OLED_FRAME_BYTES) return false;
    writeOffset += skip;
    if (count == 0) return readOffset == descriptor.patchSize;
    if ((uint32_t)readOffset + count > descriptor.patchSize ||
        (uint32_t)writeOffset + count > BMO_OLED_FRAME_BYTES) return false;
    for (uint16_t index = 0; index < count; ++index) {
      destination[writeOffset++] ^= pgm_read_byte(descriptor.patch + readOffset++);
    }
  }
  return false;
}
