// SPDX-License-Identifier: GPL-3.0-or-later
// Cihaza yazilabilen, programin icine gomulu imajlar (tools/gen_images.py uretir).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace img {
struct Blob {
  const uint8_t *p;
  size_t n;
  const char *name;
};
extern const Blob boot, boot_10;       // MCUboot (nRF52832 / _10), 0x0000'a
extern const Blob v4, v4_10;           // v4 uygulama imaji (surum 1.4.0), 0x8000'e
extern const Blob old, old_10;         // eski calisan imaj (surum 1.0.0, Daniel dist_9)
extern const Blob t_guard, t_wdt;      // TEST derlemeleri (yalniz yedek cihazlarda)
}  // namespace img
