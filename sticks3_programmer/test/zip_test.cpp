// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++17 -Wall -Wextra -I../src zip_test.cpp -o zip_test && ./zip_test <cikti.zip>
// Uretilen ZIP'i python zipfile / unzip -t ile ayrica dogrulayin (CI'da yapilir).
#include <stdio.h>
#include <stdlib.h>
#include "zipstream.h"

int main(int argc, char **argv) {
  if (argc != 2) { printf("kullanim: zip_test <cikti.zip>\n"); return 2; }
  std::vector<std::vector<uint8_t>> files;
  std::vector<zip::Entry> es;
  auto add = [&](const char *name, std::vector<uint8_t> d) {
    zip::Entry e;
    e.name = name;
    e.size = (uint32_t)d.size();
    e.crc = zip::crc32_update(0, d.data(), d.size());
    es.push_back(e);
    files.push_back(std::move(d));
  };
  std::vector<uint8_t> big(4096 * 3 + 17);
  for (size_t i = 0; i < big.size(); i++) big[i] = (uint8_t)(i * 31 + 7);
  const char *t = "EUI,70B3D5158FFF0042\nAppKey,00112233445566778899AABBCCDDEEFF\n";
  add("ozet.txt", std::vector<uint8_t>(t, t + strlen(t)));
  add("bak/70B3D5158FFF0042.bin", std::vector<uint8_t>(4096, 0xA5));
  add("bak/70B3D5158FFF0042_fw.bin", big);
  add("bos.txt", {});
  uint32_t cd_off, cd_size;
  std::vector<zip::Entry> copy = es;
  uint32_t total = zip::layout(copy, cd_off, cd_size);
  std::vector<uint8_t> out;
  bool ok = zip::write_all(
      es, [&](const uint8_t *d, size_t n) { out.insert(out.end(), d, d + n); return true; },
      [&](size_t i, const zip::Sink &sink) {
        // parcali akitma (4 KB'tan kucuk parcalarla) donanimdaki davranisi taklit eder
        size_t off = 0;
        while (off < files[i].size()) {
          size_t n = files[i].size() - off < 1000 ? files[i].size() - off : 1000;
          if (!sink(files[i].data() + off, n)) return false;
          off += n;
        }
        return true;
      },
      zip::dos_time(13, 45, 30), zip::dos_date(2026, 11, 29));
  if (!ok || out.size() != total) { printf("FAIL: boyut %zu beklenen %u\n", out.size(), total); return 1; }
  FILE *f = fopen(argv[1], "wb");
  fwrite(out.data(), 1, out.size(), f);
  fclose(f);
  printf("ZIP yazildi: %zu bayt, %zu dosya\n", out.size(), es.size());
  return 0;
}
