// SPDX-License-Identifier: GPL-3.0-or-later
//
// Okuma -> dogrulama -> yedekleme -> silme -> yazma -> geri okuma akisi.
// Donanimdan bagimsiz: Target ve Backup arayuzleri uzerinden calisir, boylece bilgisayarda
// sahte (mock) bir cihazla hata durumlari dahil test edilebilir.
#pragma once
#include "config_page.h"

namespace wf {

// nRF52 flash'ina erisim. Her fonksiyon basariyi true ile bildirir.
class Target {
 public:
  virtual ~Target() {}
  virtual bool read(uint32_t addr, uint8_t *buf, size_t n) = 0;
  // 4 KB'lik sayfayi siler (addr sayfa basi olmali).
  virtual bool erase_page(uint32_t addr) = 0;
  // 32 bit hizali kelimeleri yazar (n 4'un kati).
  virtual bool write_words(uint32_t addr, const uint8_t *data, size_t n) = 0;
};

// Yazmadan ONCE eski sayfanin kopyasini kalici saklar. Basarisizsa hicbir sey yazilmaz.
class Backup {
 public:
  virtual ~Backup() {}
  virtual bool save(const char *eui_hex, const uint8_t *page, size_t n) = 0;
};

enum class Result : uint8_t {
  OK,                 // yazildi ve dogrulandi
  READ_FAILED,        // sayfa okunamadi / iki okuma tutarsiz
  BACKUP_FAILED,      // yedek alinamadi, cihaza dokunulmadi
  WRITE_FAILED_RESTORED,   // yazma basarisiz, eski ayar geri yazildi ve dogrulandi
  WRITE_FAILED_CRITICAL,   // yazma ve geri yukleme basarisiz: ayar sayfasi bozuk olabilir
};

// Sayfayi iki kez okuyup ayni oldugunu dogrular (SWD'de tek bitlik hata riskine karsi).
inline bool read_page_stable(Target &t, uint8_t *page) {
  static uint8_t second[cfg::PAGE_SIZE];
  for (int attempt = 0; attempt < 3; attempt++) {
    if (!t.read(cfg::PAGE_ADDR, page, cfg::PAGE_SIZE)) continue;
    if (!t.read(cfg::PAGE_ADDR, second, cfg::PAGE_SIZE)) continue;
    if (memcmp(page, second, cfg::PAGE_SIZE) == 0) return true;
  }
  return false;
}

// Bir sayfa goruntusunu yazar: sil, 0xFFFFFFFF olmayan kelimeleri yaz, geri oku, karsilastir.
inline bool write_image(Target &t, const uint8_t *image) {
  static uint8_t check[cfg::PAGE_SIZE];
  if (!t.erase_page(cfg::PAGE_ADDR)) return false;
  size_t i = 0;
  while (i < cfg::PAGE_SIZE) {
    if (cfg::rd32(image + i) == cfg::BLANK) {
      i += 4;
      continue;
    }
    size_t j = i;
    while (j < cfg::PAGE_SIZE && cfg::rd32(image + j) != cfg::BLANK) j += 4;
    if (!t.write_words(cfg::PAGE_ADDR + i, image + i, j - i)) return false;
    i = j;
  }
  if (!t.read(cfg::PAGE_ADDR, check, cfg::PAGE_SIZE)) return false;
  return memcmp(check, image, cfg::PAGE_SIZE) == 0;
}

// old_page: az once read_page_stable ile okunmus ve classify() == NEEDS_UPDATE olan sayfa.
inline Result apply(Target &t, Backup &b, const uint8_t *old_page) {
  char eui[17];
  cfg::eui_hex(old_page, eui);

  // 1) Yedek. Basarisizsa cihaza dokunma.
  if (!b.save(eui, old_page, cfg::PAGE_SIZE)) return Result::BACKUP_FAILED;

  // 2) Yeni goruntuyu yaz (en fazla 3 deneme).
  static uint8_t fresh[cfg::PAGE_SIZE];
  cfg::build_new_page(old_page, fresh);
  for (int attempt = 0; attempt < 3; attempt++) {
    if (write_image(t, fresh)) return Result::OK;
  }

  // 3) Basarisiz: eski goruntuyu geri yaz (en fazla 3 deneme).
  for (int attempt = 0; attempt < 3; attempt++) {
    if (write_image(t, old_page)) return Result::WRITE_FAILED_RESTORED;
  }
  return Result::WRITE_FAILED_CRITICAL;
}

}  // namespace wf
