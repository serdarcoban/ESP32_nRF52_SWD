// SPDX-License-Identifier: GPL-3.0-or-later
//
// Gaz/su sayaci cihazinin ayar sayfasi (flash 0x2D000) icin donanimdan bagimsiz mantik.
// Arduino'ya bagimli degildir, bilgisayarda g++ ile test edilir (test/host_test.cpp).
//
// Sayfa duzeni (iot-meter/apps/gas_meter/src/main.c, struct config, 40 bayt, little-endian):
//   0x00  dev_eui          8 bayt
//   0x08  app_eui          8 bayt
//   0x10  app_key         16 bayt
//   0x20  history_interval u32   (saniye, bos = 0xFFFFFFFF -> firmware 3600 kullanir)
//   0x24  report_interval  u32   (history aralik sayisi, bos = 0xFFFFFFFF -> firmware 1 kullanir)
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace cfg {

constexpr uint32_t PAGE_ADDR = 0x2D000;
constexpr uint32_t PAGE_SIZE = 4096;
constexpr uint32_t BLANK = 0xFFFFFFFFu;

constexpr uint32_t HISTORY_SECONDS = 3600;  // kayit araligi: 1 saat (degismez)
constexpr uint32_t REPORT_HOURLY = 1;       // su an
constexpr uint32_t REPORT_TARGET = 8;       // hedef: 8 saatte bir gonder

constexpr size_t OFF_DEV_EUI = 0x00;
constexpr size_t OFF_APP_EUI = 0x08;
constexpr size_t OFF_APP_KEY = 0x10;
constexpr size_t OFF_HISTORY = 0x20;
constexpr size_t OFF_REPORT = 0x24;
constexpr size_t CONFIG_SIZE = 0x28;

// Bu projedeki tum cihazlarin EUI on eki: 70B3D5158FFF00xx
static const uint8_t EUI_PREFIX[6] = {0x70, 0xB3, 0xD5, 0x15, 0x8F, 0xFF};

enum class Status : uint8_t {
  NEEDS_UPDATE,      // saatlik (1 veya bos) -> 8 yazilabilir
  ALREADY_TARGET,    // zaten 8
  BAD_EUI,           // EUI beklenen on eke uymuyor (yanlis cihaz / bos flash)
  BAD_APP_KEY,       // AppKey tamamen 0xFF veya 0x00 (ayar sayfasi bos/bozuk)
  BAD_HISTORY,       // history_interval 3600 veya bos degil
  BAD_REPORT,        // report_interval 1, 8 veya bos degil
};

inline uint32_t rd32(const uint8_t *p) {
  uint32_t v;
  memcpy(&v, p, 4);  // ESP32 ve x86 little-endian
  return v;
}
inline void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

inline uint32_t history_of(const uint8_t *page) { return rd32(page + OFF_HISTORY); }
inline uint32_t report_of(const uint8_t *page) { return rd32(page + OFF_REPORT); }

inline bool all_bytes(const uint8_t *p, size_t n, uint8_t v) {
  for (size_t i = 0; i < n; i++)
    if (p[i] != v) return false;
  return true;
}

inline void eui_hex(const uint8_t *page, char out[17]) {
  static const char *H = "0123456789ABCDEF";
  for (int i = 0; i < 8; i++) {
    out[2 * i] = H[page[OFF_DEV_EUI + i] >> 4];
    out[2 * i + 1] = H[page[OFF_DEV_EUI + i] & 15];
  }
  out[16] = 0;
}

// Sayfayi degistirmeden once ne yapilabilecegini soyler.
inline Status classify(const uint8_t *page) {
  if (memcmp(page + OFF_DEV_EUI, EUI_PREFIX, sizeof(EUI_PREFIX)) != 0) return Status::BAD_EUI;
  const uint8_t *key = page + OFF_APP_KEY;
  if (all_bytes(key, 16, 0xFF) || all_bytes(key, 16, 0x00)) return Status::BAD_APP_KEY;
  uint32_t h = history_of(page);
  if (h != HISTORY_SECONDS && h != BLANK) return Status::BAD_HISTORY;
  uint32_t r = report_of(page);
  if (r == REPORT_TARGET) return Status::ALREADY_TARGET;
  if (r != REPORT_HOURLY && r != BLANK) return Status::BAD_REPORT;
  return Status::NEEDS_UPDATE;
}

// Yeni sayfa: eski sayfanin birebir kopyasi, yalniz iki alan degisir.
//   history_interval -> 3600 (bossa acikca yazilir; zaten 3600 ise ayni)
//   report_interval  -> 8
inline void build_new_page(const uint8_t *old_page, uint8_t *new_page) {
  memcpy(new_page, old_page, PAGE_SIZE);
  wr32(new_page + OFF_HISTORY, HISTORY_SECONDS);
  wr32(new_page + OFF_REPORT, REPORT_TARGET);
}

// Yazma sonrasi dogrulama: kimlik alanlari ve geri kalan her bayt ayni, iki alan beklenen degerde.
inline bool is_expected_result(const uint8_t *old_page, const uint8_t *now_page) {
  uint8_t want[PAGE_SIZE];
  build_new_page(old_page, want);
  return memcmp(want, now_page, PAGE_SIZE) == 0;
}

}  // namespace cfg
