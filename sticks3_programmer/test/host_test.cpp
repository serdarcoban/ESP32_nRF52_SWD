// SPDX-License-Identifier: GPL-3.0-or-later
// Bilgisayarda calisir:  g++ -std=c++17 -Wall -Wextra -I../src host_test.cpp -o host_test && ./host_test <yukle_klasoru>
//
// Gercek <EUI>.hex ayar dosyalarindan sayfa olusturur, sahte bir nRF52 flash'i uzerinde
// (silmeden yazma = bitleri yalniz 1->0 yapabilir) tum akisi ve hata durumlarini dener.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>
#include <algorithm>
#include "workflow.h"

using namespace cfg;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, msg)                                         \
  do {                                                           \
    if (cond) g_pass++;                                          \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
  } while (0)

// ---- Intel HEX -> sayfa (0x2D000 tabanli, bos = 0xFF) ----
static bool hex_to_page(const std::string &path, uint8_t *page) {
  FILE *f = fopen(path.c_str(), "r");
  if (!f) return false;
  memset(page, 0xFF, PAGE_SIZE);
  char line[600];
  uint32_t upper = 0;
  while (fgets(line, sizeof line, f)) {
    if (line[0] != ':') continue;
    auto hb = [&](int i) { unsigned v; sscanf(line + 1 + 2 * i, "%2x", &v); return (uint8_t)v; };
    uint8_t len = hb(0);
    uint32_t addr = (hb(1) << 8) | hb(2);
    uint8_t type = hb(3);
    if (type == 4) upper = ((hb(4) << 8) | hb(5)) << 16;
    else if (type == 0) {
      for (int i = 0; i < len; i++) {
        uint32_t a = upper + addr + i;
        if (a >= PAGE_ADDR && a < PAGE_ADDR + PAGE_SIZE) page[a - PAGE_ADDR] = hb(4 + i);
      }
    }
  }
  fclose(f);
  return true;
}

// ---- Sahte nRF52 flash ----
struct MockTarget : wf::Target {
  uint8_t flash[PAGE_SIZE];
  int corrupt_writes = 0;       // bu kadar write_words cagrisi bir biti bozar
  int fail_erases = 0;          // bu kadar erase_page cagrisi basarisiz olur
  int flaky_reads = 0;          // bu kadar read cagrisi rastgele bir biti degistirir
  int erase_count = 0, write_calls = 0;
  bool violation = false;       // silmeden 0->1 yazma denemesi

  bool read(uint32_t addr, uint8_t *buf, size_t n) override {
    if (addr != PAGE_ADDR || n > PAGE_SIZE) return false;
    memcpy(buf, flash, n);
    if (flaky_reads > 0) { buf[7] ^= (uint8_t)(1u << (flaky_reads % 8)); flaky_reads--; }
    return true;
  }
  bool erase_page(uint32_t addr) override {
    if (addr != PAGE_ADDR) return false;
    erase_count++;
    if (fail_erases > 0) { fail_erases--; return false; }
    memset(flash, 0xFF, PAGE_SIZE);
    return true;
  }
  bool write_words(uint32_t addr, const uint8_t *d, size_t n) override {
    write_calls++;
    if (addr < PAGE_ADDR || addr + n > PAGE_ADDR + PAGE_SIZE || (addr & 3) || (n & 3)) return false;
    for (size_t i = 0; i < n; i++) {
      uint8_t cur = flash[addr - PAGE_ADDR + i];
      if ((cur & d[i]) != d[i]) violation = true;  // gercek flash'ta 0->1 olmaz
      flash[addr - PAGE_ADDR + i] = cur & d[i];
    }
    if (corrupt_writes > 0) {  // yazilan aralikta 0x21. bayt varsa bir bitini yanlis birak
      corrupt_writes--;
      uint32_t o = addr - PAGE_ADDR;
      if (o <= 0x21 && 0x21 < o + n) flash[0x21] &= 0xFD;
    }
    return true;
  }
};

struct MockBackup : wf::Backup {
  bool ok = true;
  int saves = 0;
  std::vector<uint8_t> last;
  std::string last_eui;
  bool save(const char *eui, const uint8_t *p, size_t n) override {
    if (!ok) return false;
    saves++;
    last.assign(p, p + n);
    last_eui = eui;
    return true;
  }
};

static void make_target(MockTarget &t, const uint8_t *page) { memcpy(t.flash, page, PAGE_SIZE); }

static std::vector<std::string> list_hex(const std::string &dir) {
  std::vector<std::string> v;
  DIR *d = opendir(dir.c_str());
  if (!d) return v;
  while (dirent *e = readdir(d)) {
    std::string n = e->d_name;
    if (n.size() == 20 && n.substr(0, 6) == "70B3D5" && n.substr(16) == ".hex") v.push_back(n);
  }
  closedir(d);
  std::sort(v.begin(), v.end());
  return v;
}

int main(int argc, char **argv) {
  if (argc < 2) { printf("kullanim: %s <yukle_klasoru>\n", argv[0]); return 2; }
  std::string dir = argv[1];
  auto files = list_hex(dir);
  printf("%zu adet ayar dosyasi bulundu\n", files.size());
  CHECK(files.size() > 100, "yeterli hex dosyasi");

  // 1) Tum gercek dosyalar: siniflandirma + tam akis
  int n_update = 0, n_done = 0, n_other = 0;
  for (auto &fn : files) {
    static uint8_t page[PAGE_SIZE];
    if (!hex_to_page(dir + "/" + fn, page)) { CHECK(false, "hex okunamadi"); continue; }
    Status s = classify(page);
    char eui[17]; eui_hex(page, eui);
    // dosya adi EUI ile ayni olmali
    CHECK(fn.substr(0, 16) == eui, "dosya adi == icindeki DevEUI");
    if (s == Status::ALREADY_TARGET) { n_done++; continue; }
    if (s != Status::NEEDS_UPDATE) { n_other++; printf("  beklenmeyen durum %s: %d\n", fn.c_str(), (int)s); continue; }
    n_update++;
    MockTarget t; make_target(t, page);
    MockBackup b;
    static uint8_t before[PAGE_SIZE]; memcpy(before, t.flash, PAGE_SIZE);
    wf::Result r = wf::apply(t, b, page);
    CHECK(r == wf::Result::OK, "akis OK");
    CHECK(!t.violation, "flash kurali ihlali yok");
    CHECK(b.saves == 1 && b.last_eui == eui && memcmp(b.last.data(), before, PAGE_SIZE) == 0, "yedek eski sayfayla ayni");
    CHECK(memcmp(t.flash + OFF_DEV_EUI, before + OFF_DEV_EUI, 32) == 0, "EUI/AppEUI/AppKey degismedi");
    CHECK(history_of(t.flash) == 3600 && report_of(t.flash) == 8, "aralik 3600 / 8");
    CHECK(classify(t.flash) == Status::ALREADY_TARGET, "yazdiktan sonra ALREADY_TARGET");
    CHECK(t.write_calls == 1, "tek yazma calismasi (sadece 40 bayt)");
  }
  printf("gercek dosyalar: %d guncellenecek, %d zaten 8 saat, %d diger\n", n_update, n_done, n_other);
  CHECK(n_other == 0, "tum gercek dosyalar taninan durumda");

  // Ornek sayfalar
  static uint8_t blank_iv[PAGE_SIZE], hourly[PAGE_SIZE], eight[PAGE_SIZE];
  hex_to_page(dir + "/70B3D5158FFF0010.hex", blank_iv);   // aralik kaydi yok
  hex_to_page(dir + "/70B3D5158FFF0008.hex", hourly);     // 3600 / 1
  hex_to_page(dir + "/70B3D5158FFF0067.hex", eight);      // 3600 / 8
  CHECK(classify(blank_iv) == Status::NEEDS_UPDATE && history_of(blank_iv) == BLANK && report_of(blank_iv) == BLANK, "0010 bos aralik");
  CHECK(classify(hourly) == Status::NEEDS_UPDATE && report_of(hourly) == 1, "0008 saatlik");
  CHECK(classify(eight) == Status::ALREADY_TARGET, "0067 zaten 8");

  // 2) Reddedilmesi gerekenler
  { uint8_t p[PAGE_SIZE]; memset(p, 0xFF, PAGE_SIZE); CHECK(classify(p) == Status::BAD_EUI, "bos flash reddedilir"); }
  { uint8_t p[PAGE_SIZE]; memcpy(p, hourly, PAGE_SIZE); p[2] ^= 1; CHECK(classify(p) == Status::BAD_EUI, "yanlis EUI on eki"); }
  { uint8_t p[PAGE_SIZE]; memcpy(p, hourly, PAGE_SIZE); memset(p + OFF_APP_KEY, 0xFF, 16); CHECK(classify(p) == Status::BAD_APP_KEY, "bos AppKey"); }
  { uint8_t p[PAGE_SIZE]; memcpy(p, hourly, PAGE_SIZE); memset(p + OFF_APP_KEY, 0x00, 16); CHECK(classify(p) == Status::BAD_APP_KEY, "sifir AppKey"); }
  { uint8_t p[PAGE_SIZE]; memcpy(p, hourly, PAGE_SIZE); wr32(p + OFF_REPORT, 4); CHECK(classify(p) == Status::BAD_REPORT, "beklenmeyen rapor degeri 4"); }
  { uint8_t p[PAGE_SIZE]; memcpy(p, hourly, PAGE_SIZE); wr32(p + OFF_REPORT, 0); CHECK(classify(p) == Status::BAD_REPORT, "rapor 0 (sifira bolme) reddedilir"); }
  { uint8_t p[PAGE_SIZE]; memcpy(p, hourly, PAGE_SIZE); wr32(p + OFF_HISTORY, 60); CHECK(classify(p) == Status::BAD_HISTORY, "beklenmeyen history degeri"); }

  // 3) Sayfanin geri kalani korunur
  {
    uint8_t p[PAGE_SIZE]; memcpy(p, hourly, PAGE_SIZE);
    for (int i = 0x100; i < 0x140; i++) p[i] = (uint8_t)(i * 7);
    p[PAGE_SIZE - 1] = 0x5A;
    MockTarget t; make_target(t, p); MockBackup b;
    CHECK(wf::apply(t, b, p) == wf::Result::OK, "uzun icerikli sayfa OK");
    CHECK(memcmp(t.flash + 0x100, p + 0x100, 0x40) == 0 && t.flash[PAGE_SIZE - 1] == 0x5A, "sayfanin gerisi korundu");
    CHECK(t.write_calls == 3, "uc ayri yazma calismasi (0x00, 0x100, son bayt)");
  }

  // 4) Hata durumlari
  {  // yedek basarisiz -> cihaza dokunulmaz
    MockTarget t; make_target(t, hourly); MockBackup b; b.ok = false;
    uint8_t before[PAGE_SIZE]; memcpy(before, t.flash, PAGE_SIZE);
    CHECK(wf::apply(t, b, hourly) == wf::Result::BACKUP_FAILED, "yedek basarisiz sonucu");
    CHECK(t.erase_count == 0 && t.write_calls == 0 && memcmp(before, t.flash, PAGE_SIZE) == 0, "yedek basarisizken cihaza dokunulmadi");
  }
  {  // ilk yazma bozulur, ikinci deneme tamam
    MockTarget t; make_target(t, hourly); MockBackup b; t.corrupt_writes = 1;
    CHECK(wf::apply(t, b, hourly) == wf::Result::OK, "ilk yazma bozuk, yeniden deneme OK");
    CHECK(t.erase_count == 2 && report_of(t.flash) == 8, "iki silme, sonuc 8");
  }
  {  // uc yazma bozulur, eski ayar geri yazilir
    MockTarget t; make_target(t, hourly); MockBackup b; t.corrupt_writes = 3;
    uint8_t before[PAGE_SIZE]; memcpy(before, t.flash, PAGE_SIZE);
    CHECK(wf::apply(t, b, hourly) == wf::Result::WRITE_FAILED_RESTORED, "uc basarisiz -> geri yuklendi");
    CHECK(memcmp(before, t.flash, PAGE_SIZE) == 0, "geri yuklenen sayfa eskisiyle ayni");
  }
  {  // her sey bozulur -> kritik
    MockTarget t; make_target(t, hourly); MockBackup b; t.corrupt_writes = 100;
    CHECK(wf::apply(t, b, hourly) == wf::Result::WRITE_FAILED_CRITICAL, "surekli hata -> kritik");
    CHECK(b.saves == 1, "yine de yedek alinmisti");
  }
  {  // silme basarisiz
    MockTarget t; make_target(t, hourly); MockBackup b; t.fail_erases = 100;
    CHECK(wf::apply(t, b, hourly) == wf::Result::WRITE_FAILED_CRITICAL, "silme hep basarisiz -> kritik");
    CHECK(memcmp(t.flash, hourly, PAGE_SIZE) == 0, "silme hic olmadiysa sayfa degismedi");
  }
  {  // kararsiz okuma
    MockTarget t; make_target(t, hourly); static uint8_t p[PAGE_SIZE];
    t.flaky_reads = 1;  // ilk okuma bozuk, ikinci tamam -> tutarsiz -> tekrar
    CHECK(wf::read_page_stable(t, p) && memcmp(p, hourly, PAGE_SIZE) == 0, "tutarsiz okuma tekrarlanip duzelir");
    MockTarget t2; make_target(t2, hourly); t2.flaky_reads = 100;
    CHECK(!wf::read_page_stable(t2, p), "surekli bozuk okuma reddedilir");
  }

  printf("\n%d dogrulama gecti, %d basarisiz\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
