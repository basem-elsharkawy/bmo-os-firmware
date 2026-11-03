# BMO V1 — Lossless Optimization Report

## What changed

- Character-mode and first-boot animation frames are now stored as immutable
  XOR-delta patches against their approved base frames.
- Decoder output is byte-for-byte identical to the approved 128×64 source
  frames. The codec is entirely in RAM/flash; it does not use LittleFS, SPIFFS,
  or any external asset store.
- Removed inactive font includes and unreachable legacy menu/helper functions.
- Removed raw and retired headers from the production sketch folder and release
  archive. Original approved art is retained only in the workspace generator
  source, outside the firmware package.

## Asset result

| Asset set | Raw bytes | Compressed bytes | Saved |
|---|---:|---:|---:|
| Character frames (213) | 218,112 | 36,345 | 181,767 |
| First-boot wave (30) | 30,720 | 7,747 | 22,973 |
| **Total** | **248,832** | **44,092** | **204,740** |

The decoder consumes one shared 1 KiB temporary buffer. It is reused by all
character and first-boot clips, so animation behavior, timing, visual output,
and portal behavior remain unchanged.

## Validation

- 243 BMO frames reconstruct byte-for-byte from their compressed data.
- Static firmware contracts cover Character mode, five portals, Progress A/B
  persistence, offline embedded web assets, and Scratch encoding.

## Compilation note

The pre-optimization ESP32-C3 application binary supplied with this workspace
was 1,734,016 bytes. A fresh local Arduino compile is needed for the exact new
binary number; the expected flash reduction is about 200 KiB plus/minus codec
and linker overhead. No library source was copied or rewritten because the
lossless asset reduction already provides material flash headroom without
risking the required functionality.
