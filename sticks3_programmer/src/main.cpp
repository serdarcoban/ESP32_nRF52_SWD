// SPDX-License-Identifier: GPL-3.0-or-later
//
// StickS3 ile sahada cihaz programlama: bagla -> oku -> SECENEKLER (A: sec, B: sonraki) -> onay -> yedekle, yaz, dogrula.
//   v4 yukle        : firmware v4 + rapor araligi 8 saat (zaten 8 ise yalniz firmware)
//   v3'e geri don   : bilinen calisan eski firmware (ayar sayfasina dokunmaz)
//   Yedekler        : stick kendi WiFi'sini acar, telefonla tek ZIP indirilir, sonra silinir
// Ekran metinleri screens.h'de (20 sutun x 8 satir, yalniz ASCII).
#include <Arduino.h>
#include <M5Unified.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <time.h>
#include <string>
#include <vector>
#include "nrf_target.h"
#include "config_page.h"
#include "workflow.h"
#include "fw_flash.h"
#include "images.h"
#include "screens.h"
#include "zipstream.h"

// 0 = yalniz oku (ilk deneme icin), 1 = yazmaya izin ver (platformio.ini: -DWRITE_ENABLED=1)
#ifndef WRITE_ENABLED
#define WRITE_ENABLED 0
#endif
// 1 = menude TEST firmware'leri (gozcu / watchdog) ve "8 saat yaz" da gorunur. YALNIZ yedek cihazlar icin.
#ifndef TEST_IMAGES
#define TEST_IMAGES 0
#endif
#define PROG_VERSION "sticks3-prog 2.0"

// ======================= Ekran =======================
static uint16_t tftc(ui::Col c) {
  switch (c) {
    case ui::G: return TFT_GREEN;
    case ui::R: return TFT_RED;
    case ui::Y: return TFT_YELLOW;
    case ui::C: return TFT_CYAN;
    default: return TFT_WHITE;
  }
}

static void draw_row(int row, const ui::Line &l) {
  char b[ui::COLS + 1];
  snprintf(b, sizeof b, "%s", l.t);
  auto &d = M5.Display;
  d.fillRect(0, row * 16, 240, 16, TFT_BLACK);
  d.setTextSize(2);
  d.setTextColor(tftc(l.c), TFT_BLACK);
  d.setCursor(0, row * 16);
  d.print(b);
}

static void draw(const ui::Screen &s) {
  M5.Display.fillScreen(TFT_BLACK);
  for (int i = 0; i < s.n && i < ui::ROWS; i++) draw_row(i, s.l[i]);
}

// ======================= Yedekler (ESP'nin kendi flash'i, LittleFS) =======================
struct BakFile {
  std::string name;
  uint32_t size;
};

static std::string base_name(const char *n) {
  std::string s = n;
  size_t p = s.find_last_of('/');
  return p == std::string::npos ? s : s.substr(p + 1);
}

static void list_bak(std::vector<BakFile> &out) {
  out.clear();
  File dir = LittleFS.open("/bak");
  if (!dir) return;
  File f = dir.openNextFile();
  while (f) {
    if (!f.isDirectory()) out.push_back({base_name(f.name()), (uint32_t)f.size()});
    f = dir.openNextFile();
  }
}

static int count_devices(const std::vector<BakFile> &files) {
  std::vector<std::string> seen;
  for (auto &f : files) {
    std::string e = f.name.substr(0, 16);
    bool found = false;
    for (auto &s : seen) if (s == e) { found = true; break; }
    if (!found) seen.push_back(e);
  }
  return (int)seen.size();
}

static int used_percent() {
  size_t total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
  return total ? (int)((uint64_t)used * 100 / total) : 0;
}

// Ayar sayfasi yedegi: /bak/<EUI>.bin, /bak/<EUI>_2.bin ...
class FsBackup : public wf::Backup {
 public:
  bool save(const char *eui, const uint8_t *page, size_t n) override {
    LittleFS.mkdir("/bak");
    char path[48];
    for (int k = 0; k < 100; k++) {  // ayni cihaz tekrar gelirse uzerine yazma
      if (k == 0) snprintf(path, sizeof path, "/bak/%s.bin", eui);
      else snprintf(path, sizeof path, "/bak/%s_%d.bin", eui, k + 1);
      if (!LittleFS.exists(path)) break;
    }
    File f = LittleFS.open(path, "w");
    if (!f) return false;
    size_t w = f.write(page, n);
    f.flush();
    f.close();
    File g = LittleFS.open(path, "r");  // geri oku, boyutu ve icerigi kontrol et
    if (!g || g.size() != n) return false;
    uint8_t buf[256];
    size_t off = 0;
    while (off < n) {
      size_t m = g.read(buf, sizeof buf);
      if (m == 0 || memcmp(buf, page + off, m) != 0) { g.close(); return false; }
      off += m;
    }
    g.close();
    return w == n;
  }
};

// Firmware yedegi: seyrek dosya "NBK2" + ref_id(u32) + { adres(u32) [+ 4096 bayt] }*
// (adresin en ust biti = "referans imajla ayni, veri yok")
class FsStore : public fw::Store {
 public:
  bool free_ok() override {
    size_t total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
    return total > used && (total - used) > 64 * 1024;  // tipik yedek ~8 KB, en kotu ~100 KB
  }
  bool begin_write(const char *eui, uint32_t ref_id) override {
    LittleFS.mkdir("/bak");
    for (int k = 0; k < 200; k++) {
      if (k == 0) snprintf(path_, sizeof path_, "/bak/%s_fw.bin", eui);
      else snprintf(path_, sizeof path_, "/bak/%s_fw_%d.bin", eui, k + 1);
      if (!LittleFS.exists(path_)) break;
    }
    f_ = LittleFS.open(path_, "w");
    if (!f_) return false;
    crc_ = 0;
    bytes_ = 0;
    return put((const uint8_t *)"NBK2", 4) && put32(ref_id);
  }
  bool write_page(uint32_t addr, const uint8_t *page) override { return put32(addr) && put(page, fw::PAGE); }
  bool write_ref(uint32_t addr) override { return put32(addr | 0x80000000u); }
  bool end_write() override {
    f_.flush();
    f_.close();
    File g = LittleFS.open(path_, "r");  // geri oku: boyut ve CRC
    if (!g) return false;
    if (g.size() != bytes_) { g.close(); return false; }
    uint8_t buf[256];
    uint32_t crc = 0;
    size_t m;
    while ((m = g.read(buf, sizeof buf)) > 0) crc = fw::crc32_update(crc, buf, m);
    g.close();
    return crc == crc_;
  }
  bool begin_read(uint32_t &ref_id) override {
    f_ = LittleFS.open(path_, "r");
    if (!f_) return false;
    uint8_t h[8];
    if (f_.read(h, 8) != 8 || memcmp(h, "NBK2", 4) != 0) { f_.close(); return false; }
    ref_id = h[4] | (h[5] << 8) | (h[6] << 16) | ((uint32_t)h[7] << 24);
    return true;
  }
  bool next_page(uint32_t &addr, uint8_t *page, bool &is_ref) override {
    uint8_t a[4];
    if (f_.read(a, 4) != 4) return false;
    uint32_t v = a[0] | (a[1] << 8) | (a[2] << 16) | ((uint32_t)a[3] << 24);
    is_ref = (v & 0x80000000u) != 0;
    addr = v & 0x7FFFFFFFu;
    if (is_ref) return true;
    size_t got = 0;
    while (got < fw::PAGE) {
      size_t m = f_.read(page + got, fw::PAGE - got);
      if (m == 0) return false;
      got += m;
    }
    return true;
  }
  void end_read() override { f_.close(); }
  const char *path() const { return path_; }
  void set_path(const char *p) { snprintf(path_, sizeof path_, "%s", p); }

 private:
  bool put(const uint8_t *d, size_t n) {
    crc_ = fw::crc32_update(crc_, d, n);
    bytes_ += n;
    return f_.write(d, n) == n;
  }
  bool put32(uint32_t v) {
    uint8_t a[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    return put(a, 4);
  }
  File f_;
  char path_[72] = "";
  uint32_t crc_ = 0;
  size_t bytes_ = 0;
};

// ======================= Durum =======================
static uint8_t g_page[cfg::PAGE_SIZE];
static char g_eui[17];
static uint32_t g_old_report = 0;
static int g_variant = 0;               // 0 = nRF52832, 1 = nRF52810 (_10)
static fw::AppInfo g_app;               // cihazdaki firmware surumu (0x8000 basligi)
static cfg::Status g_status = cfg::Status::NEEDS_UPDATE;
static char g_crit_path[72] = "";       // kritik hatada geri yuklenecek yedek dosyasi

enum class Act : uint8_t { V4_SET8, V4_ONLY, SET8, ROLLBACK, T_GUARD, T_WDT, BACKUPS };
struct Item { Act act; const char *label; };
static Item g_items[8];
static const char *g_labels[8];
static int g_nitems = 0, g_sel = 0;
static Act g_act = Act::V4_SET8;        // son secilen islem ("Tekrar dene" icin)

enum class St : uint8_t { IDLE, MENU, CONFIRM, ERR, DONE, BK, WEB, DEL, DELETED, INFO };
enum class Err : uint8_t { NOCONN, UNKNOWN, BLANK, WEIRD, APPROT, CHANGED, FULL, BACKUP, WRITE, CRIT, CFG, CFG_ONLY };
static St st = St::IDLE;
static Err g_err = Err::NOCONN;
static St g_bk_from = St::IDLE;         // Yedekler'den B ile nereye donulecek (IDLE, MENU, ERR=hafiza dolu)

static void show_err(Err e, const ui::Screen &s) {
  g_err = e;
  st = St::ERR;
  draw(s);
}

static void go_idle() {
  st = St::IDLE;
  draw(ui::idle());
}

// ======================= Kayit (islem gecmisi) =======================
static void rtc_text(char *out, size_t n) {
  out[0] = 0;
  if (!M5.Rtc.isEnabled()) return;
  auto dt = M5.Rtc.getDateTime();
  if (dt.date.year < 2025) return;
  snprintf(out, n, "%04d-%02d-%02d %02d:%02d:%02d", dt.date.year, dt.date.month, dt.date.date, dt.time.hours,
           dt.time.minutes, dt.time.seconds);
}

static int log_lines() {
  File f = LittleFS.open("/log.csv", "r");
  if (!f) return 0;
  int n = 0;
  uint8_t b[128];
  size_t m;
  while ((m = f.read(b, sizeof b)) > 0)
    for (size_t i = 0; i < m; i++) if (b[i] == '\n') n++;
  f.close();
  return n;
}

// sira, acilistan beri ms, saat (varsa), EUI, islem, once: firmware / rapor, sonuc
static void log_action(const char *what, const char *result) {
  bool fresh = !LittleFS.exists("/log.csv");
  int seq = log_lines();
  File f = LittleFS.open("/log.csv", "a");
  if (!f) return;
  if (fresh) f.printf("sira,acilis_ms,saat,eui,islem,fw_once,rapor_once,sonuc\n"), seq = 0;
  char t[24], fwv[16];
  rtc_text(t, sizeof t);
  if (g_app.valid) snprintf(fwv, sizeof fwv, "%u.%u.%u", g_app.major, g_app.minor, (unsigned)g_app.rev);
  else snprintf(fwv, sizeof fwv, "yok");
  unsigned rep = g_old_report == cfg::BLANK ? 1u : (unsigned)g_old_report;
  f.printf("%d,%lu,%s,%s,%s,%s,%u,%s\n", seq, (unsigned long)millis(), t, g_eui, what, fwv, rep, result);
  f.close();
}

// ======================= Menu =======================
static bool fw_is_v4() { return g_app.valid && g_app.major == 1 && g_app.minor == 4; }

static const char *fw_tag() {
  if (!g_app.valid) return "?";
  if (g_app.major == 1 && g_app.minor == 0) return "v3";
  if (fw_is_v4()) return "v4";
  return "?";
}

static void fw_text(char *out, size_t n) {
  if (g_app.valid) snprintf(out, n, "FW %u.%u.%u %s", g_app.major, g_app.minor, (unsigned)g_app.rev, fw_tag());
  else snprintf(out, n, "FW yok");
}

static void build_menu() {
  g_nitems = 0;
  g_sel = 0;
#if WRITE_ENABLED
  bool needs = (g_status == cfg::Status::NEEDS_UPDATE);
  if (!fw_is_v4()) g_items[g_nitems++] = needs ? Item{Act::V4_SET8, "v4 yukle"} : Item{Act::V4_ONLY, "v4 yukle"};
  else if (needs) g_items[g_nitems++] = {Act::SET8, "8 saat yaz"};  // v4 ama rapor araligi 8 degil
  g_items[g_nitems++] = {Act::ROLLBACK, "v3'e geri don"};
#if TEST_IMAGES
  if (needs && !fw_is_v4()) g_items[g_nitems++] = {Act::SET8, "8 saat yaz"};
  if (g_variant == 0) {
    g_items[g_nitems++] = {Act::T_GUARD, "TEST gozcu"};
    g_items[g_nitems++] = {Act::T_WDT, "TEST watchdog"};
  }
#endif
#endif
  g_items[g_nitems++] = {Act::BACKUPS, "Yedekler"};
  for (int i = 0; i < g_nitems; i++) g_labels[i] = g_items[i].label;
}

static void screen_menu() {
  char fwt[32], l2[48];
  unsigned rep = g_old_report == cfg::BLANK ? 1u : (unsigned)g_old_report;
  fw_text(fwt, sizeof fwt);
  snprintf(l2, sizeof l2, "%s rapor:%u", fwt, rep);
  draw(ui::menu(g_eui, l2, g_labels, g_nitems, g_sel));
  st = St::MENU;
}

static const char *confirm_label(Act a) {
  switch (a) {
    case Act::V4_SET8: return "v4 yukle + 8 saat";
    case Act::V4_ONLY: return "v4 yukle";
    case Act::SET8: return "8 saat yaz";
    case Act::ROLLBACK: return "v3'e geri don";
    case Act::T_GUARD: return "TEST gozcu";
    case Act::T_WDT: return "TEST watchdog";
    default: return "";
  }
}

// ======================= Baglanti ve okuma =======================
static void chip_name(char *out, size_t n, uint32_t part) {
  if (part == 0 || part == 0xFFFFFFFFu) out[0] = 0;
  else snprintf(out, n, "nRF%X", (unsigned)part);
}

// 3 deneme; her denemede ekranda sayac. true: SWD kuruldu.
static bool connect3(NrfTarget &t, NrfInfo &info) {
  for (int i = 1; i <= 3; i++) {
    char m[24];
    snprintf(m, sizeof m, "Baglaniyor %d/3", i);
    draw(ui::reading(m));
    if (t.connect(info)) return true;
    t.finish(false);
    delay(300);
  }
  return false;
}

static void do_read() {
  NrfTarget t;
  NrfInfo info;
  if (!connect3(t, info)) {
    show_err(Err::NOCONN, ui::noconn());
    return;
  }
  if (!info.unlocked) {
    t.finish(false);
    show_err(Err::APPROT, ui::approt());
    return;
  }
  g_variant = fw::variant_for_part(info.part);
  char chip[16];
  chip_name(chip, sizeof chip, info.part);
  if (g_variant < 0 || info.codepage != 4096) {  // bizim cip degil: okunabilen her seyi goster
    char id[24] = "";
    uint8_t b[8];
    if (info.halted && t.read(cfg::PAGE_ADDR, b, 8) && !cfg::all_bytes(b, 8, 0xFF) && !cfg::all_bytes(b, 8, 0x00)) {
      static const char *H = "0123456789ABCDEF";
      for (int i = 0; i < 8; i++) { id[2 * i] = H[b[i] >> 4]; id[2 * i + 1] = H[b[i] & 15]; }
      id[16] = 0;
    }
    t.finish(false);
    show_err(Err::UNKNOWN, ui::unknown(chip, id));
    return;
  }
  if (!info.halted || !wf::read_page_stable(t, g_page)) {
    t.finish(false);
    show_err(Err::NOCONN, ui::noconn());
    return;
  }
  uint8_t hdr[32];
  g_app = fw::AppInfo();
  if (t.read(fw::APP_ADDR, hdr, sizeof hdr)) g_app = fw::parse_app_header(hdr);

  cfg::eui_hex(g_page, g_eui);
  g_old_report = cfg::report_of(g_page);
  g_status = cfg::classify(g_page);
  Serial.printf("EUI %s part=%X fw=%d.%d.%d(valid=%d) hist=%08X report=%08X status=%d\n", g_eui, (unsigned)info.part,
                g_app.major, g_app.minor, (int)g_app.rev, (int)g_app.valid, (unsigned)cfg::history_of(g_page),
                (unsigned)g_old_report, (int)g_status);

  // Cihazi DURMUS BIRAKMA: cekirdegi serbest birak, pinleri birak. Yazarken yeniden baglanilip dogrulanir.
  t.finish(false);

  char fwt[32];
  fw_text(fwt, sizeof fwt);
  bool no_id = cfg::all_bytes(g_page + cfg::OFF_DEV_EUI, 8, 0xFF) || cfg::all_bytes(g_page + cfg::OFF_DEV_EUI, 8, 0x00);
  if (no_id || g_status == cfg::Status::BAD_APP_KEY) {
    show_err(Err::BLANK, ui::blank(chip, fwt));
    return;
  }
  if (g_status == cfg::Status::BAD_EUI) {
    show_err(Err::UNKNOWN, ui::unknown(chip, g_eui));
    return;
  }
  if (g_status != cfg::Status::NEEDS_UPDATE && g_status != cfg::Status::ALREADY_TARGET) {
    show_err(Err::WEIRD, ui::weird(g_eui, fwt));
    return;
  }
#if WRITE_ENABLED
  build_menu();
  screen_menu();
#else
  char l[40];
  snprintf(l, sizeof l, "%s r:%u", fwt, g_old_report == cfg::BLANK ? 1u : (unsigned)g_old_report);
  draw(ui::info(g_eui, l));
  st = St::INFO;
#endif
}

// ======================= Yazma =======================
class UiProgress : public fw::Progress {
 public:
  explicit UiProgress(const char *eui) : eui_(eui) {}
  void step(int stage, uint32_t done, uint32_t total) override {
    uint32_t cells = total ? (uint32_t)((uint64_t)done * 12 / total) : 0;
    if (stage == stage_ && cells == cells_) return;
    bool full = stage != stage_;
    stage_ = stage;
    cells_ = cells;
    static const char *titles[] = {"YEDEK ALINIYOR", "YAZILIYOR", "DOGRULANIYOR", "GERI YUKLENIYOR"};
    ui::Screen s = ui::prog(titles[stage & 3], eui_, done, total);
    if (full) draw(s);
    else draw_row(3, s.l[3]);
  }

 private:
  const char *eui_;
  int stage_ = -1;
  uint32_t cells_ = 99;
};

// Ayar sayfasi (rapor araligi) yazimi; baglanti acik, cekirdek durmus olmali. true: yazildi ve dogrulandi.
static wf::Result write_config(NrfTarget &t, FsBackup &bak) { return wf::apply(t, bak, g_page); }

static const fw::Images *pick_images(Act act, fw::Images &out) {
  const img::Blob *boot = g_variant ? &img::boot_10 : &img::boot;
  const img::Blob *app = nullptr;
  switch (act) {
    case Act::V4_SET8:
    case Act::V4_ONLY: app = g_variant ? &img::v4_10 : &img::v4; break;
    case Act::ROLLBACK: app = g_variant ? &img::old_10 : &img::old; break;
#if TEST_IMAGES
    case Act::T_GUARD: app = (g_variant == 0) ? &img::t_guard : nullptr; break;
    case Act::T_WDT: app = (g_variant == 0) ? &img::t_wdt : nullptr; break;
#endif
    default: break;
  }
  if (!app) return nullptr;
  out = fw::Images{app->name, boot->p, boot->n, app->p, app->n};
  return &out;
}

static fw::Images ref_images() {
  return fw::Images{g_variant ? img::old_10.name : img::old.name, g_variant ? img::boot_10.p : img::boot.p,
                    g_variant ? img::boot_10.n : img::boot.n, g_variant ? img::old_10.p : img::old.p,
                    g_variant ? img::old_10.n : img::old.n};
}

static void done_screen(const char *fwline) {
  st = St::DONE;
  draw(ui::done(g_eui, fwline));
}

static void do_action(Act act) {
  g_act = act;
  NrfTarget t;
  NrfInfo info;
  FsBackup bak;
  // Onay beklerken baglanti kopmus olabilir: yeniden baglan, ayni cihaz oldugunu dogrula
  static uint8_t again[cfg::PAGE_SIZE];
  if (!connect3(t, info) || !info.unlocked || !info.halted || fw::variant_for_part(info.part) != g_variant ||
      !wf::read_page_stable(t, again) || memcmp(again, g_page, cfg::PAGE_SIZE) != 0) {
    t.finish(false);
    show_err(Err::CHANGED, ui::changed());
    return;
  }

  const char *what = confirm_label(act);

  if (act == Act::SET8) {  // yalniz ayar
    draw(ui::prog("AYAR YAZILIYOR", g_eui, 0, 1));
    wf::Result r = write_config(t, bak);
    switch (r) {
      case wf::Result::OK: {
        t.finish(true);
        log_action(what, "OK");
        char fwt[32];
        fw_text(fwt, sizeof fwt);
        done_screen(fwt);
        return;
      }
      case wf::Result::BACKUP_FAILED:
        t.finish(false);
        log_action(what, "YEDEK_ALINAMADI");
        show_err(Err::BACKUP, ui::e_backup(g_eui));
        return;
      case wf::Result::WRITE_FAILED_RESTORED:
        t.finish(true);
        log_action(what, "YAZMA_HATASI_GERI_YUKLENDI");
        show_err(Err::WRITE, ui::e_write(g_eui));
        return;
      default:
        t.finish(false);
        log_action(what, "AYAR_KRITIK");
        show_err(Err::CFG_ONLY, ui::e_cfg_only(g_eui));
        return;
    }
  }

  fw::Images im;
  if (!pick_images(act, im)) {
    t.finish(false);
    show_err(Err::CHANGED, ui::changed());
    return;
  }
  FsStore store;
  if (!store.free_ok()) {
    t.finish(false);
    log_action(what, "HAFIZA_DOLU");
    show_err(Err::FULL, ui::full(g_eui));
    return;
  }
  fw::Images ref = ref_images();
  UiProgress pr(g_eui);
  draw(ui::prog("YEDEK ALINIYOR", g_eui, 0, 1));
  fw::Result r = fw::update(t, store, im, g_eui, ref, &pr);
  switch (r) {
    case fw::Result::OK: {
      const char *fwline = (act == Act::ROLLBACK) ? "FW 1.0.0 v3" : (act == Act::T_GUARD || act == Act::T_WDT) ? "FW test" : "FW 1.4.0 v4";
      if (act == Act::V4_SET8) {  // sonra rapor araligi
        draw(ui::prog("AYAR YAZILIYOR", g_eui, 0, 1));
        wf::Result c = write_config(t, bak);
        if (c != wf::Result::OK) {
          t.finish(c == wf::Result::WRITE_FAILED_RESTORED);
          log_action(what, "FW_OK_AYAR_YAZILAMADI");
          show_err(Err::CFG, ui::e_cfg(g_eui));
          return;
        }
      }
      t.finish(true);  // yeni firmware ile yeniden baslar
      log_action(what, "OK");
      done_screen(fwline);
      return;
    }
    case fw::Result::STORE_FULL:
      t.finish(false);
      log_action(what, "HAFIZA_DOLU");
      show_err(Err::FULL, ui::full(g_eui));
      return;
    case fw::Result::BACKUP_FAILED:
      t.finish(false);
      log_action(what, "YEDEK_ALINAMADI");
      show_err(Err::BACKUP, ui::e_backup(g_eui));
      return;
    case fw::Result::WRITE_FAILED_RESTORED:
      t.finish(true);
      log_action(what, "YAZMA_HATASI_GERI_YUKLENDI");
      show_err(Err::WRITE, ui::e_write(g_eui));
      return;
    default:
      t.finish(false);
      snprintf(g_crit_path, sizeof g_crit_path, "%s", store.path());
      log_action(what, "KRITIK");
      show_err(Err::CRIT, ui::e_crit(g_eui));
      return;
  }
}

// Kritik hata ekraninda A: yedekten geri yuklemeyi yeniden dene.
static void retry_restore() {
  NrfTarget t;
  NrfInfo info;
  if (!connect3(t, info) || !info.unlocked) {
    t.finish(false);
    show_err(Err::CRIT, ui::e_crit(g_eui));
    return;
  }
  FsStore store;
  store.set_path(g_crit_path);
  fw::Images ref = ref_images();
  UiProgress pr(g_eui);
  draw(ui::prog("GERI YUKLENIYOR", g_eui, 0, 1));
  bool ok = false;
  for (int i = 0; i < 3 && !ok; i++) ok = fw::restore_area(t, store, ref, &pr);
  t.finish(ok);
  log_action("geri yukleme tekrari", ok ? "GERI_YUKLENDI" : "KRITIK");
  if (ok) show_err(Err::WRITE, ui::e_write(g_eui));
  else show_err(Err::CRIT, ui::e_crit(g_eui));
}

// ======================= Yedek WiFi sayfasi =======================
static WebServer server(80);
static DNSServer dns;
static bool g_web_on = false;
static char g_ssid[16] = "";
static const char *WEB_PASS = "12345678";

static std::string read_text(const char *path) {
  std::string s;
  File f = LittleFS.open(path, "r");
  if (!f) return s;
  uint8_t b[256];
  size_t m;
  while ((m = f.read(b, sizeof b)) > 0) s.append((const char *)b, m);
  f.close();
  return s;
}

static void hex_of(std::string &out, const uint8_t *p, size_t n) {
  static const char *H = "0123456789ABCDEF";
  for (size_t i = 0; i < n; i++) { out += H[p[i] >> 4]; out += H[p[i] & 15]; }
}

// Insan okunur ozet: hangi cihaz, ayar icerigi, hangi islem, ne zaman
static std::string build_summary(const std::vector<BakFile> &files, const char *phone_time) {
  std::string o;
  char b[160];
  o += "SAYAC PROGRAMLAYICI YEDEK OZETI\r\n";
  snprintf(b, sizeof b, "Indirme zamani (telefon): %s\r\n", phone_time[0] ? phone_time : "bilinmiyor");
  o += b;
  snprintf(b, sizeof b, "Stick: %s\r\nYazilim: %s (%s %s)\r\n", g_ssid, PROG_VERSION, __DATE__, __TIME__);
  o += b;
  snprintf(b, sizeof b, "Stick acilistan beri: %lu sn\r\nHafiza: %u / %u bayt kullanilmis\r\n\r\n",
           (unsigned long)(millis() / 1000), (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
  o += b;
  o += "== Cihaz ayar yedekleri (bak/<EUI>.bin, ayar sayfasi 0x2D000) ==\r\n";
  for (auto &f : files) {
    if (f.size != cfg::PAGE_SIZE || f.name.find("_fw") != std::string::npos) continue;
    std::string path = "/bak/" + f.name;
    File g = LittleFS.open(path.c_str(), "r");
    uint8_t p[cfg::CONFIG_SIZE];
    if (!g || g.read(p, sizeof p) != sizeof p) { o += f.name + ": okunamadi\r\n"; continue; }
    g.close();
    o += f.name + "\r\n  EUI: ";
    hex_of(o, p + cfg::OFF_DEV_EUI, 8);
    o += "\r\n  AppEUI: ";
    hex_of(o, p + cfg::OFF_APP_EUI, 8);
    o += "\r\n  AppKey: ";
    hex_of(o, p + cfg::OFF_APP_KEY, 16);
    snprintf(b, sizeof b, "\r\n  history_interval: %lu  report_interval: %lu\r\n", (unsigned long)cfg::history_of(p),
             (unsigned long)cfg::report_of(p));
    o += b;
  }
  o += "\r\n== Firmware yedekleri (bak/<EUI>_fw*.bin, NBK2 seyrek bicim) ==\r\n";
  for (auto &f : files) {
    if (f.name.find("_fw") == std::string::npos) continue;
    snprintf(b, sizeof b, "%s  %u bayt\r\n", f.name.c_str(), (unsigned)f.size);
    o += b;
  }
  o += "\r\nIslem kaydi: islem_kaydi.csv (sira, acilis_ms, saat, EUI, islem, once, sonuc)\r\n";
  return o;
}

struct Src {
  std::string zip_name;
  std::string path;   // LittleFS yolu (mem bos ise)
  std::string mem;    // bellekte uretilmis icerik
  bool is_mem = false;
};

static uint32_t crc_of_file(const std::string &path, uint32_t &size) {
  File f = LittleFS.open(path.c_str(), "r");
  uint32_t crc = 0;
  size = 0;
  if (!f) return 0;
  uint8_t b[512];
  size_t m;
  while ((m = f.read(b, sizeof b)) > 0) { crc = zip::crc32_update(crc, b, m); size += (uint32_t)m; }
  f.close();
  return crc;
}

static void handle_root() {
  std::vector<BakFile> files;
  list_bak(files);
  uint32_t total = 0;
  for (auto &f : files) total += f.size;
  char head[256];
  snprintf(head, sizeof head, "%d cihaz, %d dosya, %u KB", count_devices(files), (int)files.size(), (unsigned)(total / 1024));
  std::string h =
      "<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<title>Yedekler</title><style>body{font-family:sans-serif;margin:24px;max-width:520px}"
      "a.b{display:block;background:#1b6ef3;color:#fff;text-align:center;padding:20px;font-size:22px;border-radius:12px;text-decoration:none}"
      "p{line-height:1.5}</style></head><body><h2>Sayaç programlayıcı yedekleri</h2><p>";
  h += head;
  h += "</p><a class=\"b\" id=\"d\" href=\"/yedek.zip\">Yedekleri indir (ZIP)</a>"
       "<p>İndirme başlamazsa bu sayfayı Chrome veya Safari'de aç: <b>http://192.168.4.1</b></p>"
       "<p>ZIP'i telefonda açıp içindekileri gör, Serdar'a gönder. Sonra stick'te A tuşuyla yedekleri sil.</p>"
       "<script>var n=new Date();document.getElementById('d').href='/yedek.zip?t='+Math.floor(n.getTime()/1000)+'&z='+n.getTimezoneOffset();</script>"
       "</body></html>";
  server.send(200, "text/html; charset=utf-8", h.c_str());
}

static void handle_zip() {
  long t_epoch = server.hasArg("t") ? atol(server.arg("t").c_str()) : 0;
  long tz_min = server.hasArg("z") ? atol(server.arg("z").c_str()) : 0;
  char phone[24] = "", stamp[24] = "";
  uint16_t dt = 0, dd = zip::DOS_DATE_DEFAULT;
  if (t_epoch > 1700000000L) {
    time_t lt = (time_t)(t_epoch - tz_min * 60);
    struct tm tmv;
    gmtime_r(&lt, &tmv);
    snprintf(phone, sizeof phone, "%04d-%02d-%02d %02d:%02d:%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    snprintf(stamp, sizeof stamp, "%04d%02d%02d_%02d%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min);
    dt = zip::dos_time(tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    dd = zip::dos_date(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
  } else {
    snprintf(stamp, sizeof stamp, "zamansiz");
  }

  std::vector<BakFile> files;
  list_bak(files);
  std::vector<Src> src;
  std::vector<zip::Entry> es;
  {
    Src s;
    s.zip_name = "ozet.txt";
    s.is_mem = true;
    s.mem = build_summary(files, phone);
    src.push_back(s);
  }
  if (LittleFS.exists("/log.csv")) {
    Src s;
    s.zip_name = "islem_kaydi.csv";
    s.path = "/log.csv";
    src.push_back(s);
  }
  for (auto &f : files) {
    Src s;
    s.zip_name = "bak/" + f.name;
    s.path = "/bak/" + f.name;
    src.push_back(s);
  }
  for (auto &s : src) {
    zip::Entry e;
    e.name = s.zip_name;
    if (s.is_mem) {
      e.size = (uint32_t)s.mem.size();
      e.crc = zip::crc32_update(0, (const uint8_t *)s.mem.data(), s.mem.size());
    } else {
      e.crc = crc_of_file(s.path, e.size);
    }
    es.push_back(e);
  }
  uint32_t cd_off, cd_size;
  std::vector<zip::Entry> tmp = es;
  uint32_t total = zip::layout(tmp, cd_off, cd_size);

  WiFiClient c = server.client();
  char hdr[256];
  snprintf(hdr, sizeof hdr,
           "HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\nContent-Length: %u\r\n"
           "Content-Disposition: attachment; filename=\"yedek_%s_%s.zip\"\r\nConnection: close\r\n\r\n",
           (unsigned)total, g_ssid, stamp);
  c.write((const uint8_t *)hdr, strlen(hdr));

  int stall = 0;
  zip::Sink sink = [&](const uint8_t *p, size_t n) -> bool {
    size_t off = 0;
    while (off < n) {
      if (!c.connected()) return false;
      size_t w = c.write(p + off, n - off);
      if (w == 0) {
        delay(2);
        if (++stall > 2500) return false;  // ~5 sn ilerleme yok
        continue;
      }
      stall = 0;
      off += w;
    }
    return true;
  };
  zip::DataFn data = [&](size_t i, const zip::Sink &out) -> bool {
    if (src[i].is_mem) return out((const uint8_t *)src[i].mem.data(), src[i].mem.size());
    File f = LittleFS.open(src[i].path.c_str(), "r");
    if (!f) return false;
    uint8_t b[1024];
    size_t m;
    uint32_t sent = 0;
    while ((m = f.read(b, sizeof b)) > 0) {
      if (!out(b, m)) { f.close(); return false; }
      sent += (uint32_t)m;
    }
    f.close();
    return sent == es[i].size;  // dosya aradan degisirse ZIP bozuk gider: baglantiyi kes
  };
  bool ok = zip::write_all(es, sink, data, dt, dd);
  c.flush();
  c.stop();
  Serial.printf("zip %s: %u bayt\n", ok ? "gonderildi" : "YARIDA KESILDI", (unsigned)total);
}

static void handle_redirect() {  // captive portal: bilinmeyen her adres ana sayfaya
  server.sendHeader("Location", "http://192.168.4.1/", true);
  server.send(302, "text/plain", "");
}

static void web_start() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(g_ssid, sizeof g_ssid, "STICK-%02X%02X", mac[4], mac[5]);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(g_ssid, WEB_PASS);
  delay(100);
  dns.start(53, "*", WiFi.softAPIP());
  server.on("/", HTTP_GET, handle_root);
  server.on("/yedek.zip", HTTP_GET, handle_zip);
  server.onNotFound(handle_redirect);
  server.begin();
  g_web_on = true;
}

static void web_stop() {
  if (!g_web_on) return;
  server.stop();
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  g_web_on = false;
}

static void screen_web() {
  std::vector<BakFile> files;
  list_bak(files);
  st = St::WEB;
  draw(ui::web(g_ssid, WEB_PASS, (int)files.size()));
}

static void screen_bk() {
  std::vector<BakFile> files;
  list_bak(files);
  st = St::BK;
  draw(ui::bk(count_devices(files), used_percent()));
}

static void delete_all_backups() {
  std::vector<BakFile> files;
  list_bak(files);
  for (auto &f : files) LittleFS.remove(("/bak/" + f.name).c_str());
}

// ======================= Tuslar =======================
static void leave_bk() {
  if (g_bk_from == St::MENU) screen_menu();
  else if (g_bk_from == St::ERR) {
    FsStore s;
    if (s.free_ok()) { st = St::CONFIRM; draw(ui::confirm(confirm_label(g_act), g_eui)); }
    else show_err(Err::FULL, ui::full(g_eui));
  } else go_idle();
}

static void on_buttons(bool a, bool b) {
  switch (st) {
    case St::IDLE:
      if (a) do_read();
      else if (b) { g_bk_from = St::IDLE; screen_bk(); }
      break;
    case St::INFO:
      if (a) go_idle();
      break;
    case St::MENU:
      if (b) {
        g_sel = (g_sel + 1) % g_nitems;
        screen_menu();
      } else if (a) {
        Act act = g_items[g_sel].act;
        if (act == Act::BACKUPS) { g_bk_from = St::MENU; screen_bk(); }
        else {
          g_act = act;
          st = St::CONFIRM;
          draw(ui::confirm(confirm_label(act), g_eui));
        }
      }
      break;
    case St::CONFIRM:
      if (a) do_action(g_act);
      else if (b) screen_menu();  // iptal: menuye don, cihaz zaten serbest
      break;
    case St::ERR:
      switch (g_err) {
        case Err::NOCONN: case Err::UNKNOWN: case Err::BLANK: case Err::WEIRD: case Err::CFG: case Err::CFG_ONLY:
        case Err::CHANGED:
          if (a) do_read();
          else if (b) go_idle();
          break;
        case Err::APPROT:
          if (b) go_idle();
          break;
        case Err::FULL:
          if (a) { g_bk_from = St::ERR; screen_bk(); }
          else if (b) go_idle();
          break;
        case Err::BACKUP: case Err::WRITE:
          if (a) do_action(g_act);
          else if (b) go_idle();
          break;
        case Err::CRIT:
          if (a) retry_restore();
          else if (b) go_idle();
          break;
      }
      break;
    case St::DONE:
      if (a) go_idle();
      break;
    case St::BK:
      if (a) { web_start(); screen_web(); }
      else if (b) leave_bk();
      break;
    case St::WEB:
      if (a) {
        std::vector<BakFile> files;
        list_bak(files);
        st = St::DEL;
        draw(ui::del((int)files.size()));
      } else if (b) {
        web_stop();
        screen_bk();
      }
      break;
    case St::DEL:
      if (a) {
        web_stop();
        delete_all_backups();
        st = St::DELETED;
        draw(ui::deleted());
      } else if (b) screen_web();
      break;
    case St::DELETED:
      if (a) {
        if (g_bk_from == St::ERR) leave_bk();
        else go_idle();
      }
      break;
  }
}

void setup() {
  auto cfg_m5 = M5.config();
  M5.begin(cfg_m5);
  M5.Display.setRotation(1);  // yatay 240x135
  M5.Display.setBrightness(80);
  Serial.begin(115200);
  if (!LittleFS.begin(true)) Serial.println("LittleFS baslatilamadi");
  go_idle();
}

void loop() {
  M5.update();
  bool a = M5.BtnA.wasPressed();   // KEY1
  bool b = M5.BtnB.wasPressed();   // KEY2
  if (a || b) {
    Serial.printf("tus: A=%d B=%d durum=%d\n", a, b, (int)st);
    on_buttons(a, b);
  }
  if (g_web_on) {
    dns.processNextRequest();
    server.handleClient();
  }
  delay(10);
}
