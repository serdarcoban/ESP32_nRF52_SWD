// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tam firmware yazma: yedekle -> sil -> yaz -> dogrula (basarisizsa yedekten geri yukle).
// Ayar sayfasina (0x2D000: EUI, AppEUI, AppKey, araliklar) ASLA dokunmaz: silinen/yazilan alan 0x2D000'de biter.
// Donanimdan bagimsizdir (wf::Target + Store), bilgisayarda sahte cihazla test edilir.
#pragma once
#include <functional>
#include "workflow.h"

namespace fw {

constexpr uint32_t PAGE = 4096;
constexpr uint32_t BOOT_ADDR = 0x00000;    // MCUboot
constexpr uint32_t APP_ADDR = 0x08000;     // uygulama imaji (slot 0)
constexpr uint32_t AREA_END = 0x2D000;     // burasi ve sonrasi (ayar sayfasi) dokunulmaz
constexpr uint32_t APP_MAX = AREA_END - APP_ADDR;           // 151552 bayt
constexpr uint32_t APP_MAGIC = 0x96f3b83du;                 // MCUboot imaj basligi

// Ilerleme bildirimi (ekrandaki cubuk icin). done/total: o asamanin icinde.
enum Stage : int { ST_BACKUP = 0, ST_WRITE = 1, ST_VERIFY = 2, ST_RESTORE = 3 };
class Progress {
 public:
  virtual ~Progress() {}
  virtual void step(int stage, uint32_t done, uint32_t total) = 0;
};

struct Images {
  const char *name;
  const uint8_t *boot;
  size_t boot_len;
  const uint8_t *app;
  size_t app_len;
};

struct AppInfo {
  bool valid = false;  // MCUboot imaj basligi var mi
  uint8_t major = 0, minor = 0;
  uint16_t rev = 0;
};

inline uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

// 0x8000'deki ilk 32 bayttan imaj surumunu okur (MCUboot basligi: magic, ... sürüm 20. bayttan).
inline AppInfo parse_app_header(const uint8_t *h) {
  AppInfo a;
  if (le32(h) != APP_MAGIC) return a;
  a.valid = true;
  a.major = h[20];
  a.minor = h[21];
  a.rev = (uint16_t)(h[22] | (h[23] << 8));
  return a;
}

// 0 = nRF52832, 1 = nRF52810 (_10 derlemeleri), -1 = taninmayan cip
inline int variant_for_part(uint32_t part) {
  if (part == 0x52832) return 0;
  if (part == 0x52810) return 1;
  return -1;
}

// Gomulu imajlarin makul olup olmadigi (derleme/kopyalama hatasina karsi).
inline bool image_ok(const Images &im) {
  if (!im.boot || !im.app) return false;
  if (im.boot_len < 1024 || im.boot_len > 0x4000) return false;
  if (im.app_len < 1024 || im.app_len > APP_MAX) return false;
  if (!parse_app_header(im.app).valid) return false;
  // MCUboot'un kendi basligindaki toplam boyut (hdr + img) dosya boyutundan buyuk olamaz
  uint32_t hdr = im.app[8] | (im.app[9] << 8);
  uint32_t isz = le32(im.app + 12);
  if (hdr != 32 || hdr + isz > im.app_len) return false;
  return true;
}

// Yedek ortami. Yalniz 0xFF olmayan 4 KB'lik sayfalar saklanir (seyrek dosya).
//
// Yer tasarrufu: cihazdaki sayfa "referans imaj" (bilinen calisan eski surum) ile ayniysa sayfa
// saklanmaz, yalnizca "bu adres referans ile ayni" isareti saklanir. Sahadaki cihazlarin cogu ayni
// firmware'i calistirdigindan bir cihazin yedegi ~8 KB'a iner (ayar sayfasi + reboot log).
class Store {
 public:
  virtual ~Store() {}
  virtual bool free_ok() = 0;                                  // yeterli yer var mi
  virtual bool begin_write(const char *eui, uint32_t ref_id) = 0;   // yeni yedek dosyasi
  virtual bool write_page(uint32_t addr, const uint8_t *page) = 0;  // 4096 bayt
  virtual bool write_ref(uint32_t addr) = 0;                   // bu sayfa referans imajla ayni
  virtual bool end_write() = 0;                                // yaz, kapat, geri oku, dogrula
  virtual bool begin_read(uint32_t &ref_id) = 0;               // son yazilan yedegi ac
  // false: bitti. is_ref=true ise page DOLDURULMAZ (cagiran referanstan uretir).
  virtual bool next_page(uint32_t &addr, uint8_t *page, bool &is_ref) = 0;
  virtual void end_read() = 0;
};

inline uint32_t crc32_update(uint32_t crc, const uint8_t *d, size_t n) {
  crc = ~crc;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

// Referans imajin kimligi: yedek baska bir referansla geri yuklenmesin.
inline uint32_t ref_id_of(const Images &r) {
  uint32_t c = crc32_update(0, r.boot, r.boot_len);
  return crc32_update(c, r.app, r.app_len);
}

enum class Result : uint8_t {
  OK,
  STORE_FULL,              // yedek icin yer yok, cihaza dokunulmadi
  BACKUP_FAILED,           // yedek alinamadi, cihaza dokunulmadi
  WRITE_FAILED_RESTORED,   // yazma basarisiz, yedekten geri yuklendi ve dogrulandi
  WRITE_FAILED_CRITICAL,   // yazma ve geri yukleme basarisiz (cihaz acilmayabilir; yedek dosya duruyor)
};

inline bool page_blank(const uint8_t *p) {
  for (uint32_t i = 0; i < PAGE; i += 4)
    if (le32(p + i) != 0xFFFFFFFFu) return false;
  return true;
}

// Bir sayfayi iki kez okuyup ayni oldugunu dogrular.
inline bool read_stable(wf::Target &t, uint32_t addr, uint8_t *buf) {
  static uint8_t second[PAGE];
  for (int attempt = 0; attempt < 3; attempt++) {
    if (!t.read(addr, buf, PAGE)) continue;
    if (!t.read(addr, second, PAGE)) continue;
    if (memcmp(buf, second, PAGE) == 0) return true;
  }
  return false;
}

// Beklenen icerik: bootloader 0'da, uygulama 0x8000'de, geri kalani 0xFF.
inline uint8_t expected_byte(const Images &im, uint32_t a) {
  if (a >= BOOT_ADDR && a < BOOT_ADDR + im.boot_len) return im.boot[a - BOOT_ADDR];
  if (a >= APP_ADDR && a < APP_ADDR + im.app_len) return im.app[a - APP_ADDR];
  return 0xFF;
}

inline bool page_matches_ref(const uint8_t *page, const Images &ref, uint32_t addr) {
  for (uint32_t i = 0; i < PAGE; i++)
    if (page[i] != expected_byte(ref, addr + i)) return false;
  return true;
}

// 0 .. AREA_END arasini (+ ayar sayfasi, bilgi icin) sayfa sayfa yedekler.
inline bool backup_area(wf::Target &t, Store &s, const char *eui, const Images &ref, Progress *pr = nullptr) {
  static uint8_t page[PAGE];
  if (!s.begin_write(eui, ref_id_of(ref))) return false;
  const uint32_t total = AREA_END / PAGE + 1;
  for (uint32_t a = 0; a <= AREA_END; a += PAGE) {  // AREA_END dahil: ayar sayfasi da yedege girer
    if (pr) pr->step(ST_BACKUP, a / PAGE, total);
    if (!read_stable(t, a, page)) return false;
    if (page_blank(page)) continue;
    bool ok = (a < AREA_END && page_matches_ref(page, ref, a)) ? s.write_ref(a) : s.write_page(a, page);
    if (!ok) return false;
  }
  bool ok = s.end_write();
  if (ok && pr) pr->step(ST_BACKUP, total, total);
  return ok;
}

// data'daki 0xFFFFFFFF olmayan kelime dizilerini yazar (n 4'un kati olmali; cagiran doldurur).
inline bool write_runs(wf::Target &t, uint32_t addr, const uint8_t *data, size_t n) {
  size_t i = 0;
  while (i < n) {
    if (le32(data + i) == 0xFFFFFFFFu) {
      i += 4;
      continue;
    }
    size_t j = i;
    while (j < n && le32(data + j) != 0xFFFFFFFFu) j += 4;
    if (!t.write_words(addr + i, data + i, j - i)) return false;
    i = j;
  }
  return true;
}

// Silme; pr verilirse silinen sayfa sayisini (0..45) ST_WRITE/ST_RESTORE icinde bildirir.
inline bool erase_area(wf::Target &t, Progress *pr = nullptr, int stage = ST_WRITE, uint32_t total = 0) {
  for (uint32_t a = 0; a < AREA_END; a += PAGE) {
    if (pr) pr->step(stage, a / PAGE, total ? total : AREA_END / PAGE);
    if (!t.erase_page(a)) return false;
  }
  return true;
}

// Okuma gecici bozulabilir (SWD): bir sayfa tutmazsa 3 kez daha okunur, ancak hepsi tutmazsa hata sayilir.
inline bool read_equals(wf::Target &t, uint32_t addr, const std::function<bool(const uint8_t *)> &same) {
  static uint8_t page[PAGE];
  for (int attempt = 0; attempt < 3; attempt++) {
    if (t.read(addr, page, PAGE) && same(page)) return true;
  }
  return false;
}

inline bool verify_area(wf::Target &t, const Images &im, Progress *pr = nullptr) {
  for (uint32_t a = 0; a < AREA_END; a += PAGE) {
    if (pr) pr->step(ST_VERIFY, a / PAGE, AREA_END / PAGE);
    bool ok = read_equals(t, a, [&](const uint8_t *page) {
      for (uint32_t i = 0; i < PAGE; i++)
        if (page[i] != expected_byte(im, a + i)) return false;
      return true;
    });
    if (!ok) return false;
  }
  return true;
}

// Geri yukleme: yedekteki sayfalari yazar; ayar sayfasi (>= AREA_END) YAZILMAZ ve silinmez.
inline bool restore_area(wf::Target &t, Store &s, const Images &ref, Progress *pr = nullptr) {
  static uint8_t page[PAGE], refpage[PAGE];
  uint32_t stored_ref = 0;
  if (!s.begin_read(stored_ref)) return false;
  bool ref_ok = (stored_ref == ref_id_of(ref));
  s.end_read();
  // Geri yukleme ilerlemesi: 45 silme + (en cok) 45 yazma = 90 adim
  if (!erase_area(t, pr, ST_RESTORE, 2 * (AREA_END / PAGE))) return false;
  if (!s.begin_read(stored_ref)) return false;
  uint32_t a;
  bool is_ref = false, ok = true;
  while (ok && s.next_page(a, page, is_ref)) {
    if (a >= AREA_END) continue;
    if (pr) pr->step(ST_RESTORE, AREA_END / PAGE + a / PAGE, 2 * (AREA_END / PAGE));
    if (is_ref) {
      if (!ref_ok) { ok = false; break; }  // baska referansla alinmis yedek: guvenme
      for (uint32_t i = 0; i < PAGE; i++) page[i] = expected_byte(ref, a + i);
    }
    ok = write_runs(t, a, page, PAGE);
  }
  s.end_read();
  if (!ok) return false;
  // dogrula: yedekteki her sayfa aynen yerinde, yedekte olmayan sayfalar bos
  if (!s.begin_read(stored_ref)) return false;
  static uint8_t seen[AREA_END / PAGE];
  memset(seen, 0, sizeof seen);
  while (ok && s.next_page(a, page, is_ref)) {
    if (a >= AREA_END) continue;
    seen[a / PAGE] = 1;
    if (is_ref) for (uint32_t i = 0; i < PAGE; i++) page[i] = expected_byte(ref, a + i);
    ok = read_equals(t, a, [&](const uint8_t *p) { return memcmp(p, page, PAGE) == 0; });
  }
  s.end_read();
  for (uint32_t p = 0; ok && p < AREA_END / PAGE; p++) {
    if (seen[p]) continue;
    ok = read_equals(t, p * PAGE, [&](const uint8_t *q) { return page_blank(q); });
  }
  (void)refpage;
  return ok;
}

inline bool program(wf::Target &t, const Images &im, Progress *pr = nullptr) {
  static uint8_t pad[PAGE];
  // ST_WRITE adimlari: 45 silme + imaj sayfalari (4 KB'lik parcalar)
  const uint32_t erase_n = AREA_END / PAGE;
  const uint32_t img_n = (uint32_t)((im.boot_len + PAGE - 1) / PAGE + (im.app_len + PAGE - 1) / PAGE);
  const uint32_t total = erase_n + img_n;
  uint32_t done = erase_n;
  if (!erase_area(t, pr, ST_WRITE, total)) return false;
  // 4 bayta hizala (sondaki kelime icin 0xFF dolgusu)
  auto write_img = [&](uint32_t base, const uint8_t *d, size_t len) -> bool {
    size_t whole = len & ~(size_t)3;
    for (size_t off = 0; off < whole; off += PAGE) {
      size_t n = whole - off < PAGE ? whole - off : PAGE;
      if (pr) pr->step(ST_WRITE, done, total);
      if (!write_runs(t, base + off, d + off, n)) return false;
      done++;
    }
    if (len != whole) {
      memset(pad, 0xFF, 4);
      memcpy(pad, d + whole, len - whole);
      if (!write_runs(t, base + whole, pad, 4)) return false;
    }
    return true;
  };
  if (!write_img(BOOT_ADDR, im.boot, im.boot_len)) return false;
  if (!write_img(APP_ADDR, im.app, im.app_len)) return false;
  if (pr) pr->step(ST_WRITE, total, total);
  return verify_area(t, im, pr);
}

// Ayar sayfasi onceden dogrulanmis olmali. Basarisizsa yedekten eski firmware geri yazilir.
// ref: cihazdaki beklenen eski firmware (yedeklerde yer tasarrufu icin), ornegin gomulu "old" imaji.
inline Result update(wf::Target &t, Store &s, const Images &im, const char *eui, const Images &ref,
                     Progress *pr = nullptr) {
  if (!image_ok(im) || !image_ok(ref)) return Result::BACKUP_FAILED;  // gomulu imaj bozuk: cihaza dokunma
  if (!s.free_ok()) return Result::STORE_FULL;
  if (!backup_area(t, s, eui, ref, pr)) return Result::BACKUP_FAILED;

  for (int attempt = 0; attempt < 3; attempt++)
    if (program(t, im, pr)) return Result::OK;

  for (int attempt = 0; attempt < 3; attempt++)
    if (restore_area(t, s, ref, pr)) return Result::WRITE_FAILED_RESTORED;
  return Result::WRITE_FAILED_CRITICAL;
}

}  // namespace fw
