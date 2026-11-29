// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sikistirmasiz ("stored") ZIP, akitilarak uretilir: dosya boyutu ve CRC32 onceden bilindigi icin
// toplam boyut (Content-Length) bastan hesaplanir. Donanimdan bagimsiz; bilgisayarda test edilir.
#pragma once
#include <stdint.h>
#include <string.h>
#include <functional>
#include <string>
#include <vector>

namespace zip {

struct Entry {
  std::string name;   // ZIP icindeki yol, ASCII
  uint32_t size = 0;
  uint32_t crc = 0;   // CRC-32 (IEEE), veri uzerinden
  uint32_t offset = 0;
};

using Sink = std::function<bool(const uint8_t *, size_t)>;
// Dosya idx'in verisini sink'e akitir (tam size bayt).
using DataFn = std::function<bool(size_t idx, const Sink &sink)>;

inline uint32_t crc32_update(uint32_t crc, const uint8_t *d, size_t n) {
  crc = ~crc;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

inline uint16_t dos_time(int h, int m, int s) { return (uint16_t)((h << 11) | (m << 5) | (s / 2)); }
inline uint16_t dos_date(int y, int mo, int d) { return (uint16_t)(((y - 1980) << 9) | (mo << 5) | d); }
constexpr uint16_t DOS_DATE_DEFAULT = (0 << 9) | (1 << 5) | 1;  // 1980-01-01

inline void p16(std::vector<uint8_t> &b, uint16_t v) { b.push_back(v & 255); b.push_back(v >> 8); }
inline void p32(std::vector<uint8_t> &b, uint32_t v) { p16(b, v & 0xFFFF); p16(b, v >> 16); }

inline std::vector<uint8_t> local_header(const Entry &e, uint16_t dt, uint16_t dd) {
  std::vector<uint8_t> b;
  p32(b, 0x04034b50);
  p16(b, 10);  // gereken surum
  p16(b, 0);   // bayrak
  p16(b, 0);   // yontem: stored
  p16(b, dt);
  p16(b, dd);
  p32(b, e.crc);
  p32(b, e.size);
  p32(b, e.size);
  p16(b, (uint16_t)e.name.size());
  p16(b, 0);
  b.insert(b.end(), e.name.begin(), e.name.end());
  return b;
}

inline std::vector<uint8_t> central_header(const Entry &e, uint16_t dt, uint16_t dd) {
  std::vector<uint8_t> b;
  p32(b, 0x02014b50);
  p16(b, 20);  // olusturan
  p16(b, 10);
  p16(b, 0);
  p16(b, 0);
  p16(b, dt);
  p16(b, dd);
  p32(b, e.crc);
  p32(b, e.size);
  p32(b, e.size);
  p16(b, (uint16_t)e.name.size());
  p16(b, 0);  // extra
  p16(b, 0);  // yorum
  p16(b, 0);  // disk
  p16(b, 0);  // ic nitelik
  p32(b, 0);  // dis nitelik
  p32(b, e.offset);
  b.insert(b.end(), e.name.begin(), e.name.end());
  return b;
}

inline std::vector<uint8_t> eocd(uint16_t count, uint32_t cd_size, uint32_t cd_off) {
  std::vector<uint8_t> b;
  p32(b, 0x06054b50);
  p16(b, 0);
  p16(b, 0);
  p16(b, count);
  p16(b, count);
  p32(b, cd_size);
  p32(b, cd_off);
  p16(b, 0);
  return b;
}

// Ofsetleri atar, toplam bayt sayisini dondurur.
inline uint32_t layout(std::vector<Entry> &es, uint32_t &cd_off, uint32_t &cd_size) {
  uint32_t off = 0;
  for (auto &e : es) {
    e.offset = off;
    off += 30 + (uint32_t)e.name.size() + e.size;
  }
  cd_off = off;
  cd_size = 0;
  for (auto &e : es) cd_size += 46 + (uint32_t)e.name.size();
  return cd_off + cd_size + 22;
}

inline bool write_all(std::vector<Entry> &es, const Sink &sink, const DataFn &data, uint16_t dt, uint16_t dd) {
  uint32_t cd_off, cd_size;
  layout(es, cd_off, cd_size);
  for (size_t i = 0; i < es.size(); i++) {
    auto h = local_header(es[i], dt, dd);
    if (!sink(h.data(), h.size())) return false;
    if (es[i].size && !data(i, sink)) return false;
  }
  for (auto &e : es) {
    auto h = central_header(e, dt, dd);
    if (!sink(h.data(), h.size())) return false;
  }
  auto t = eocd((uint16_t)es.size(), cd_size, cd_off);
  return sink(t.data(), t.size());
}

}  // namespace zip
