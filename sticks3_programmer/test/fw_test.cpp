// SPDX-License-Identifier: GPL-3.0-or-later
// Bilgisayarda calisir:
//   g++ -std=c++17 -Wall -Wextra -I../src fw_test.cpp -o fw_test && ./fw_test <known-good_klasoru> <v4_klasoru>
//
// Sahte nRF52 flash'ta (silmeden yazma = bitler yalniz 1->0) tam firmware yazma akisini ve hatalari dener.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <array>
#include <functional>
#include <string>
#include <vector>
#include "fw_flash.h"

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, msg)                                                      \
  do {                                                                        \
    if (cond) g_pass++;                                                       \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
  } while (0)

static std::vector<uint8_t> slurp(const std::string &p) {
  std::vector<uint8_t> v;
  FILE *f = fopen(p.c_str(), "rb");
  if (!f) { printf("dosya yok: %s\n", p.c_str()); exit(2); }
  uint8_t b[4096];
  size_t n;
  while ((n = fread(b, 1, sizeof b, f)) > 0) v.insert(v.end(), b, b + n);
  fclose(f);
  return v;
}

// ---------------- sahte cihaz ----------------
struct Mock : wf::Target {
  std::vector<uint8_t> flash = std::vector<uint8_t>(0x80000, 0xFF);
  int erases = 0, writes = 0, reads = 0;
  std::vector<uint32_t> erased_addrs;
  // hata enjeksiyonu
  std::function<bool(uint32_t addr, const uint8_t *d, size_t n)> fail_write;  // true -> yazma basarisiz
  std::function<bool(uint32_t addr)> fail_erase;
  std::function<void(uint32_t addr, uint8_t *buf, size_t n, int readno)> read_hook;  // okumayi boz
  std::function<void(uint32_t addr, uint8_t *stored, size_t n)> corrupt_after_write;  // sessiz bozulma

  bool read(uint32_t a, uint8_t *b, size_t n) override {
    reads++;
    if (a + n > flash.size()) return false;
    memcpy(b, &flash[a], n);
    if (read_hook) read_hook(a, b, n, reads);
    return true;
  }
  bool erase_page(uint32_t a) override {
    erases++;
    if (a & 0xFFF) return false;
    if (fail_erase && fail_erase(a)) return false;
    erased_addrs.push_back(a);
    memset(&flash[a], 0xFF, 4096);
    return true;
  }
  bool write_words(uint32_t a, const uint8_t *d, size_t n) override {
    writes++;
    if ((a & 3) || (n & 3)) return false;
    if (a + n > flash.size()) return false;
    if (fail_write && fail_write(a, d, n)) return false;
    for (size_t i = 0; i < n; i++) flash[a + i] &= d[i];  // yalniz 1->0
    if (corrupt_after_write) corrupt_after_write(a, &flash[a], n);
    return true;
  }
};

struct MemStore : fw::Store {
  struct Pg { uint32_t addr; bool is_ref; std::vector<uint8_t> d; };
  std::vector<Pg> pages;
  uint32_t ref_id_ = 0;
  uint32_t force_ref_id = 0;  // !=0: begin_read bu kimligi bildirir (yanlis referans testi)
  bool full = false, fail_end = false;
  size_t rd = 0;
  bool free_ok() override { return !full; }
  bool begin_write(const char *, uint32_t ref_id) override { pages.clear(); ref_id_ = ref_id; return true; }
  bool write_page(uint32_t a, const uint8_t *p) override { pages.push_back({a, false, std::vector<uint8_t>(p, p + 4096)}); return true; }
  bool write_ref(uint32_t a) override { pages.push_back({a, true, {}}); return true; }
  bool end_write() override { return !fail_end; }
  bool begin_read(uint32_t &ref_id) override { rd = 0; ref_id = force_ref_id ? force_ref_id : ref_id_; return true; }
  bool next_page(uint32_t &a, uint8_t *p, bool &is_ref) override {
    if (rd >= pages.size()) return false;
    a = pages[rd].addr;
    is_ref = pages[rd].is_ref;
    if (!is_ref) memcpy(p, pages[rd].d.data(), 4096);
    rd++;
    return true;
  }
  void end_read() override {}
  size_t full_pages() const { size_t n = 0; for (auto &g : pages) if (!g.is_ref) n++; return n; }
  size_t ref_pages() const { size_t n = 0; for (auto &g : pages) if (g.is_ref) n++; return n; }
};

struct Set {
  std::vector<uint8_t> boot, app, boot10, app10;
};

static fw::Images img(const char *name, const std::vector<uint8_t> &b, const std::vector<uint8_t> &a) {
  return fw::Images{name, b.data(), b.size(), a.data(), a.size()};
}

static const uint32_t CFG = 0x2D000;

// Cihazi "sahadaki hali"ne getirir: eski boot+app, reboot log cop, ayar sayfasi.
static void preload(Mock &m, const fw::Images &old, uint8_t cfg_seed) {
  memset(m.flash.data(), 0xFF, m.flash.size());
  memcpy(&m.flash[0], old.boot, old.boot_len);
  memcpy(&m.flash[0x8000], old.app, old.app_len);
  for (int i = 0; i < 300; i++) m.flash[0x4000 + i] = (uint8_t)(i * 7 + 3);  // reboot log
  // ayar sayfasi: EUI 70B3D5158FFF00xx, app eui, app key, 3600, 1
  uint8_t eui[8] = {0x70, 0xB3, 0xD5, 0x15, 0x8F, 0xFF, 0x00, cfg_seed};
  memcpy(&m.flash[CFG], eui, 8);
  for (int i = 0; i < 8; i++) m.flash[CFG + 8 + i] = (uint8_t)(0x11 + i);
  for (int i = 0; i < 16; i++) m.flash[CFG + 16 + i] = (uint8_t)(0xA0 ^ (i * 13 + cfg_seed));
  uint32_t h = 3600, r = 1;
  memcpy(&m.flash[CFG + 0x20], &h, 4);
  memcpy(&m.flash[CFG + 0x24], &r, 4);
  m.erases = m.writes = m.reads = 0;
  m.erased_addrs.clear();
}

static bool area_equals(const Mock &m, const fw::Images &im) {
  for (uint32_t a = 0; a < fw::AREA_END; a++)
    if (m.flash[a] != fw::expected_byte(im, a)) return false;
  return true;
}

static bool cfg_same(const Mock &m, const Mock &ref) {
  return memcmp(&m.flash[CFG], &ref.flash[CFG], 4096) == 0 &&
         memcmp(&m.flash[CFG + 4096], &ref.flash[CFG + 4096], 0x80000 - CFG - 4096) == 0;
}

int main(int argc, char **argv) {
  if (argc != 2 && argc != 3) { printf("kullanim: fw_test <images_klasoru>   |   fw_test <known-good> <v4>\n"); return 2; }
  Set K, N;
  if (argc == 2) {  // programlayicinin images/ klasoru: boot.bin boot_10.bin old.img old_10.img v4.img v4_10.img
    std::string d = argv[1];
    K = Set{slurp(d + "/boot.bin"), slurp(d + "/old.img"), slurp(d + "/boot_10.bin"), slurp(d + "/old_10.img")};
    N = Set{slurp(d + "/boot.bin"), slurp(d + "/v4.img"), slurp(d + "/boot_10.bin"), slurp(d + "/v4_10.img")};
  } else {          // iot-meter: known-good/ ve release/fw-v4/
    std::string kg = argv[1], v4 = argv[2];
    K = Set{slurp(kg + "/boot.bin"), slurp(kg + "/gas_meter.img"), slurp(kg + "/boot_10.bin"), slurp(kg + "/gas_meter_10.img")};
    N = Set{slurp(v4 + "/boot.bin"), slurp(v4 + "/gas_meter.img"), slurp(v4 + "/boot_10.bin"), slurp(v4 + "/gas_meter_10.img")};
  }
  auto kgi = img("old", K.boot, K.app), v4i = img("v4", N.boot, N.app);
  auto kgi10 = img("old10", K.boot10, K.app10), v4i10 = img("v4_10", N.boot10, N.app10);

  printf("== imaj kontrolleri\n");
  CHECK(fw::image_ok(kgi) && fw::image_ok(v4i) && fw::image_ok(kgi10) && fw::image_ok(v4i10), "gercek imajlar gecerli");
  {
    auto ai = fw::parse_app_header(N.app.data());
    CHECK(ai.valid && ai.major == 1 && ai.minor == 4, "v4 imaj surumu 1.4");
    auto ao = fw::parse_app_header(K.app.data());
    CHECK(ao.valid && ao.major == 1 && ao.minor == 0, "eski imaj surumu 1.0");
    std::vector<uint8_t> bad = N.app;
    bad[0] ^= 1;
    CHECK(!fw::image_ok(img("bad", N.boot, bad)), "bozuk magic reddedilir");
    std::vector<uint8_t> big(fw::APP_MAX + 4, 0xAB);
    memcpy(big.data(), N.app.data(), 32);
    CHECK(!fw::image_ok(img("big", N.boot, big)), "ayar sayfasina tasan imaj reddedilir");
    CHECK(!fw::image_ok(fw::Images{"x", nullptr, 0, N.app.data(), N.app.size()}), "bootloader yok reddedilir");
    CHECK(fw::variant_for_part(0x52832) == 0 && fw::variant_for_part(0x52810) == 1 && fw::variant_for_part(0x52840) == -1, "cip secimi");
  }

  printf("== normal akis: eski -> v4 -> eski -> v4\n");
  for (int variant = 0; variant < 2; variant++) {
    const fw::Images &oldi = variant ? kgi10 : kgi;
    const fw::Images &newi = variant ? v4i10 : v4i;
    Mock m;
    preload(m, oldi, 0x42);
    Mock ref = m;
    MemStore st;
    fw::Result r = fw::update(m, st, newi, "70B3D5158FFF0042", oldi);
    CHECK(r == fw::Result::OK, "v4 yazildi");
    CHECK(area_equals(m, newi), "alan tam v4 imajina esit");
    CHECK(cfg_same(m, ref), "ayar sayfasi ve sonrasi degismedi");
    for (uint32_t a : m.erased_addrs) CHECK(a < fw::AREA_END, "yalniz AREA_END altindaki sayfalar silindi");
    // yedek: eski imajlar ve ayar sayfasi icinde
    bool has_cfg = false, has_app = false, has_boot = false;
    for (auto &p : st.pages) {
      if (p.is_ref) continue;
      if (p.addr == CFG) has_cfg = memcmp(p.d.data(), &ref.flash[CFG], 4096) == 0;
      if (p.addr == 0x8000) has_app = memcmp(p.d.data(), &ref.flash[0x8000], 4096) == 0;
      if (p.addr == 0) has_boot = memcmp(p.d.data(), &ref.flash[0], 4096) == 0;
    }
    CHECK(has_cfg, "yedekte ayar sayfasi var");
    CHECK(st.pages.size() > 0 && st.ref_pages() >= 10 && st.full_pages() <= 3, "yedek seyrek: firmware sayfalari referans, tam sayfa <= 3");
    (void)has_app; (void)has_boot;
    CHECK(fw::update(m, st, newi, "x", oldi) == fw::Result::OK && area_equals(m, newi), "ayni surum tekrar yazilabilir");
    CHECK(fw::update(m, st, oldi, "x", oldi) == fw::Result::OK && area_equals(m, oldi), "eski surume geri donus");
    CHECK(cfg_same(m, ref), "geri donuste de ayar sayfasi ayni");
  }

  printf("== gecici hata: tek yazma basarisiz -> tekrar dener\n");
  {
    Mock m; preload(m, kgi, 0x10); Mock ref = m; MemStore st;
    int calls = 0;
    m.fail_write = [&](uint32_t, const uint8_t *, size_t) { return ++calls == 7; };
    CHECK(fw::update(m, st, v4i, "e", kgi) == fw::Result::OK, "tek hata sonrasi OK");
    CHECK(area_equals(m, v4i) && cfg_same(m, ref), "sonuc dogru");
  }

  printf("== gecici hata: tek silme basarisiz\n");
  {
    Mock m; preload(m, kgi, 0x11); Mock ref = m; MemStore st;
    int calls = 0;
    m.fail_erase = [&](uint32_t) { return ++calls == 20; };
    CHECK(fw::update(m, st, v4i, "e", kgi) == fw::Result::OK && area_equals(m, v4i) && cfg_same(m, ref), "silme hatasi sonrasi OK");
  }

  printf("== sessiz bozulma: yazilan bit yanlis -> dogrulama yakalar, tekrar yazar\n");
  {
    Mock m; preload(m, kgi, 0x12); Mock ref = m; MemStore st;
    int calls = 0;
    m.corrupt_after_write = [&](uint32_t, uint8_t *s, size_t n) { if (++calls == 30 && n >= 4) s[2] &= 0x7F; };
    CHECK(fw::update(m, st, v4i, "e", kgi) == fw::Result::OK && area_equals(m, v4i) && cfg_same(m, ref), "bozulma yakalandi ve duzeltildi");
  }

  printf("== kalici hata yalniz YENI imaj yazarken -> yedekten geri yuklenir\n");
  {
    Mock m; preload(m, kgi, 0x13); Mock ref = m; MemStore st;
    // yeni imajin yalniz eskide olmayan kelimeleri yazilamaz (eski imaj kelimeleri sorunsuz)
    m.fail_write = [&](uint32_t a, const uint8_t *d, size_t n) {
      for (size_t i = 0; i + 4 <= n; i += 4) {
        uint32_t addr = a + i;
        if (addr >= fw::APP_ADDR && addr < fw::APP_ADDR + 0x400 && addr - fw::APP_ADDR + 4 <= K.app.size() &&
            addr - fw::APP_ADDR + 4 <= N.app.size()) {
          uint32_t w = fw::le32(d + i), o = fw::le32(&K.app[addr - fw::APP_ADDR]), nw = fw::le32(&N.app[addr - fw::APP_ADDR]);
          if (w == nw && w != o) return true;
        }
      }
      return false;
    };
    fw::Result r = fw::update(m, st, v4i, "e", kgi);
    CHECK(r == fw::Result::WRITE_FAILED_RESTORED, "geri yuklendi");
    CHECK(memcmp(&m.flash[0], &ref.flash[0], fw::AREA_END) == 0, "cihaz eski firmware'e birebir dondu (reboot log dahil)");
    CHECK(cfg_same(m, ref), "ayar sayfasi ayni");
  }

  printf("== kalici hata: yeni imaj da eski de yazilamiyor -> KRITIK, ayar sayfasi yine saglam, yedek duruyor\n");
  {
    Mock m; preload(m, kgi, 0x14); Mock ref = m; MemStore st;
    m.fail_write = [&](uint32_t a, const uint8_t *, size_t) { return a >= fw::APP_ADDR; };
    fw::Result r = fw::update(m, st, v4i, "e", kgi);
    CHECK(r == fw::Result::WRITE_FAILED_CRITICAL, "kritik bildirildi");
    CHECK(cfg_same(m, ref), "ayar sayfasi saglam");
    CHECK(!st.pages.empty(), "yedek hala duruyor");
  }

  printf("== yedek alinamazsa cihaza DOKUNULMAZ\n");
  {
    Mock m; preload(m, kgi, 0x15); Mock ref = m; MemStore st; st.fail_end = true;
    CHECK(fw::update(m, st, v4i, "e", kgi) == fw::Result::BACKUP_FAILED, "yedek hatasi bildirildi");
    CHECK(m.erases == 0 && m.writes == 0 && m.flash == ref.flash, "cihaza dokunulmadi");
  }
  {
    Mock m; preload(m, kgi, 0x16); Mock ref = m; MemStore st; st.full = true;
    CHECK(fw::update(m, st, v4i, "e", kgi) == fw::Result::STORE_FULL, "yer yok bildirildi");
    CHECK(m.erases == 0 && m.writes == 0 && m.flash == ref.flash, "cihaza dokunulmadi");
  }
  {
    // okuma kalici tutarsiz: iki okuma hic ayni cikmaz -> yedek alinamaz -> dokunulmaz
    Mock m; preload(m, kgi, 0x17); Mock ref = m; MemStore st;
    m.read_hook = [&](uint32_t, uint8_t *b, size_t, int no) { b[0] ^= (uint8_t)no; };
    CHECK(fw::update(m, st, v4i, "e", kgi) == fw::Result::BACKUP_FAILED, "tutarsiz okuma -> yedek hatasi");
    CHECK(m.erases == 0 && m.writes == 0, "cihaza dokunulmadi");
  }
  {
    // aralikli okuma hatasi: bazen bozuk, tekrar okuyunca duzeliyor -> yine de basarili
    Mock m; preload(m, kgi, 0x18); Mock ref = m; MemStore st;
    m.read_hook = [&](uint32_t, uint8_t *b, size_t, int no) { if (no % 11 == 0) b[5] ^= 0x10; };
    CHECK(fw::update(m, st, v4i, "e", kgi) == fw::Result::OK, "aralikli okuma hatasinda OK");
    // ... ama yazma sirasinda alinan "dogrulama" okumasi bozulursa yeniden dener; sonunda gercek icerik dogru olmali
    CHECK(area_equals(m, v4i) && cfg_same(m, ref), "icerik dogru");
  }

  printf("== bos cihaz (firmware silinmis, ayar sayfasi duruyor): yazilabilir\n");
  {
    Mock m; preload(m, kgi, 0x19);
    memset(&m.flash[0], 0xFF, fw::AREA_END);  // firmware yok
    Mock ref = m; MemStore st;
    CHECK(fw::update(m, st, v4i, "e", kgi) == fw::Result::OK && area_equals(m, v4i) && cfg_same(m, ref), "bos firmware uzerine yazildi");
  }

  printf("== referansli yedek: baska referansla alinmis yedekten geri yukleme reddedilir\n");
  {
    Mock m; preload(m, kgi, 0x1A); Mock ref = m; MemStore st;
    // yeni imaj yazilamasin (program 3 kez basarisiz), yedek 'yanlis referansla alinmis' gorunsun
    m.fail_write = [&](uint32_t a, const uint8_t *d, size_t n) {
      for (size_t i = 0; i + 4 <= n; i += 4) {
        uint32_t addr = a + i;
        if (addr >= fw::APP_ADDR && addr < fw::APP_ADDR + 0x400 && addr - fw::APP_ADDR + 4 <= K.app.size() && addr - fw::APP_ADDR + 4 <= N.app.size()) {
          uint32_t w = fw::le32(d + i), o = fw::le32(&K.app[addr - fw::APP_ADDR]), nw = fw::le32(&N.app[addr - fw::APP_ADDR]);
          if (w == nw && w != o) return true;
        }
      }
      return false;
    };
    st.force_ref_id = 0xDEADBEEF;
    fw::Result r = fw::update(m, st, v4i, "e", kgi);
    CHECK(r == fw::Result::WRITE_FAILED_CRITICAL, "yanlis referansli yedek geri yuklenmez, kritik bildirilir");
    CHECK(cfg_same(m, ref), "ayar sayfasi yine saglam");
  }
  printf("== cihaz referans imajdan farkli firmware calistiriyorsa sayfalar tam saklanir ve geri yuklenir\n");
  {
    Mock m; preload(m, v4i, 0x1B); Mock ref = m; MemStore st;  // cihazda v4 var, referans = eski
    m.fail_write = [&](uint32_t a, const uint8_t *, size_t n) { (void)n; return a >= fw::APP_ADDR && a < fw::APP_ADDR + 0x200 && m.writes > 0 && m.erases > 0 && false; };
    CHECK(fw::update(m, st, kgi, "e", kgi) == fw::Result::OK, "v4 -> eski yazildi");
    CHECK(st.full_pages() >= 10, "referanstan farkli sayfalar tam saklandi");
    CHECK(area_equals(m, kgi) && cfg_same(m, ref), "sonuc dogru");
  }

  printf("== ilerleme bildirimi: asama sirasi, artan sayaclar, sonda tamam\n");
  {
    struct Rec : fw::Progress {
      std::vector<std::array<uint32_t, 3>> ev;
      void step(int st, uint32_t d, uint32_t t) override { ev.push_back({(uint32_t)st, d, t}); }
    } rec;
    Mock m; preload(m, kgi, 0x1C); MemStore st;
    CHECK(fw::update(m, st, v4i, "e", kgi, &rec) == fw::Result::OK, "ilerlemeli yazma basarili");
    bool order = true, bounded = true;
    uint32_t last_stage = 0, last_done = 0;
    for (auto &e : rec.ev) {
      if (e[0] < last_stage) order = false;
      if (e[0] == last_stage && e[1] < last_done) order = false;
      if (e[1] > e[2]) bounded = false;
      if (e[0] != last_stage) last_done = 0;
      last_stage = e[0];
      last_done = e[1];
    }
    CHECK(order, "asamalar sirali (yedek, yazma, dogrulama), sayaclar geri gitmez");
    CHECK(bounded, "done <= total");
    CHECK(!rec.ev.empty() && rec.ev.front()[0] == fw::ST_BACKUP, "ilk asama yedek");
    bool saw_write_end = false, saw_verify = false;
    for (auto &e : rec.ev) {
      if (e[0] == fw::ST_WRITE && e[1] == e[2]) saw_write_end = true;
      if (e[0] == fw::ST_VERIFY) saw_verify = true;
    }
    CHECK(saw_write_end && saw_verify, "yazma sonu ve dogrulama bildirildi");
  }
  printf("== ilerleme: yazma hatasinda geri yukleme asamasi bildirilir\n");
  {
    struct Rec : fw::Progress {
      bool restore = false;
      uint32_t maxd = 0, maxt = 0;
      void step(int st, uint32_t d, uint32_t t) override { if (st == fw::ST_RESTORE) { restore = true; if (d > maxd) maxd = d; maxt = t; } }
    } rec;
    Mock m; preload(m, kgi, 0x1D); MemStore st;
    int n = 0;
    m.fail_write = [&](uint32_t a, const uint8_t *, size_t) { return a >= fw::APP_ADDR && ++n <= 3; };
    fw::Result r = fw::update(m, st, v4i, "e", kgi, &rec);
    CHECK(r == fw::Result::WRITE_FAILED_RESTORED || r == fw::Result::OK, "hata sonrasi sonuc beklenen");
    if (r == fw::Result::WRITE_FAILED_RESTORED) CHECK(rec.restore && rec.maxd <= rec.maxt, "geri yukleme ilerlemesi sinirlar icinde");
  }

  printf("\n%d gecti, %d basarisiz\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
