// SPDX-License-Identifier: GPL-3.0-or-later
//
// StickS3 ile sahada cihaz ayari: bagla -> oku -> dogrula -> menu (A: sec, B: sonraki) -> onay -> yaz -> dogrula -> cikar.
// Menu: "8 saat yaz" (yalniz ayar), "v4 + 8 saat" (firmware + ayar), "ESKI surum" (geri donus).
// Ekranda yalniz ASCII (Turkce karakter yok; yerlesik font desteklemiyor).
#include <Arduino.h>
#include <M5Unified.h>
#include <LittleFS.h>
#include <Preferences.h>
#include "nrf_target.h"
#include "config_page.h"
#include "workflow.h"
#include "fw_flash.h"
#include "images.h"

// 0 = yalniz oku (ilk deneme icin varsayilan), 1 = yazmaya izin ver (platformio.ini: -DWRITE_ENABLED=1)
#ifndef WRITE_ENABLED
#define WRITE_ENABLED 0
#endif
// 1 = menude TEST firmware'leri (gozcu / watchdog) da gorunur. YALNIZ yedek cihazlar icin.
#ifndef TEST_IMAGES
#define TEST_IMAGES 0
#endif

// ---------- Yedek: ESP'nin kendi flash'ina (LittleFS) ----------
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

// ---------- Firmware yedegi: seyrek dosya ----------
// "NBK2" + ref_id(u32) + { adres(u32) [+ 4096 bayt] }*   adresin en ust biti = "referans imajla ayni, veri yok"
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

// ---------- Durum ----------
static uint8_t g_page[cfg::PAGE_SIZE];
static char g_eui[17];
static uint32_t g_old_report = 0;
static Preferences prefs;
static uint32_t g_done_count = 0;
static int g_variant = 0;               // 0 = nRF52832, 1 = nRF52810 (_10)
static fw::AppInfo g_app;               // cihazdaki firmware surumu (0x8000 basligi)
static cfg::Status g_status = cfg::Status::NEEDS_UPDATE;

enum class Act : uint8_t { SET8, V4_SET8, V4_ONLY, ROLLBACK, COUNTER0, T_GUARD, T_WDT };
struct Item { Act act; const char *label; };
static Item g_items[6];
static int g_nitems = 0, g_sel = 0;

enum class State { IDLE, MENU, CONFIRM, MESSAGE };
static State state = State::IDLE;

static void show(uint16_t color, const char *l1, const char *l2 = "", const char *l3 = "",
                 const char *l4 = "", const char *l5 = "", const char *l6 = "") {
  auto &d = M5.Display;
  d.fillScreen(TFT_BLACK);
  d.setTextSize(2);
  d.setCursor(0, 0);
  d.setTextColor(color, TFT_BLACK);
  d.println(l1);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.println(l2);
  d.println(l3);
  d.println(l4);
  d.println(l5);
  d.println(l6);
}

static void screen_idle() {
  char n[24];
  snprintf(n, sizeof n, "Yapilan: %u", (unsigned)g_done_count);
  show(TFT_GREEN, "HAZIR", "Cihaza baglan,", "pil takili olsun", n, "", "A: Oku");
  state = State::IDLE;
}

static void message(uint16_t color, const char *a, const char *b = "", const char *c = "",
                    const char *d = "", const char *e = "") {
  show(color, a, b, c, d, e, "A: tamam");
  state = State::MESSAGE;
}

static void log_line(const char *eui, const char *what, uint32_t from, uint32_t to) {
  File f = LittleFS.open("/log.csv", "a");
  if (f) {
    f.printf("%s,%s,%u,%u,%lu\n", eui, what, (unsigned)from, (unsigned)to, (unsigned long)millis());
    f.close();
  }
}

// ---------- Menu ----------
static void build_menu() {
  g_nitems = 0;
  g_sel = 0;
#if WRITE_ENABLED
  bool needs = (g_status == cfg::Status::NEEDS_UPDATE);
  if (needs) g_items[g_nitems++] = {Act::SET8, "8 saat yaz"};
  g_items[g_nitems++] = needs ? Item{Act::V4_SET8, "YENI v4 + 8 saat"} : Item{Act::V4_ONLY, "YENI v4 yukle"};
  g_items[g_nitems++] = {Act::ROLLBACK, "ESKI v3 surum"};
  // Sayac sifirlama yalniz v4 firmware ile calisir (GPREGRET istegini v4 okur)
  if (g_app.valid && g_app.major == 1 && g_app.minor >= 4) g_items[g_nitems++] = {Act::COUNTER0, "SAYAC SIFIRLA"};
#if TEST_IMAGES
  if (g_variant == 0) {
    g_items[g_nitems++] = {Act::T_GUARD, "TEST gozcu"};
    g_items[g_nitems++] = {Act::T_WDT, "TEST watchdog"};
  }
#endif
#endif
}

// Imaj basligi 1.0.0 = Daniel'in v3'u (payload v3), 1.4.0 = yeni v4
static const char *fw_tag() {
  if (!g_app.valid) return "?";
  if (g_app.major == 1 && g_app.minor == 0) return "v3";
  if (g_app.major == 1 && g_app.minor == 4) return "v4";
  return "?";
}

static void screen_menu() {
  char l2[48], l3[64];
  unsigned rep = g_old_report == cfg::BLANK ? 1u : (unsigned)g_old_report;
  if (g_app.valid) snprintf(l2, sizeof l2, "FW %u.%u.%u %s rapor:%u", g_app.major, g_app.minor, (unsigned)g_app.rev, fw_tag(), rep);
  else snprintf(l2, sizeof l2, "FW yok rapor:%u", rep);
  snprintf(l3, sizeof l3, "%d/%d %s", g_sel + 1, g_nitems, g_items[g_sel].label);
  show(TFT_CYAN, g_eui, l2, l3, "", "A: SEC", "B: sonraki");
  state = State::MENU;
}

static void screen_confirm() {
  show(TFT_YELLOW, "ONAY", g_items[g_sel].label, g_eui, "Kablo+pil takili", "A: EVET, YAZ", "B: iptal");
  state = State::CONFIRM;
}

// ---------- Okuma ----------
static void do_read() {
  show(TFT_YELLOW, "Okunuyor...", "", "Cihazi cikarmayin");
  NrfTarget t;
  NrfInfo info;
  if (!t.connect(info)) {
    t.finish(false);
    char id[24];
    snprintf(id, sizeof id, "ID: %08X", (unsigned)info.idcode);
    message(TFT_RED, "HATA", "Cihaz yok/yanitsiz", id, "Kablo, GND, pil?");
    return;
  }
  if (!info.unlocked) {
    t.finish(false);
    message(TFT_RED, "HATA", "Cihaz kilitli", "(APPROTECT)", "Okunamaz");
    return;
  }
  g_variant = fw::variant_for_part(info.part);
  if (!info.halted || g_variant < 0 || info.codepage != 4096) {
    char a[24], b[24];
    snprintf(a, sizeof a, "Cip: %X", (unsigned)info.part);
    snprintf(b, sizeof b, "Sayfa: %u", (unsigned)info.codepage);
    t.finish(false);
    message(TFT_RED, "HATA", "Beklenmeyen cip", a, b, info.halted ? "" : "Durdurulamadi");
    return;
  }
  if (!wf::read_page_stable(t, g_page)) {
    t.finish(false);
    message(TFT_RED, "HATA", "Okuma tutarsiz", "Kabloyu kontrol", "edip tekrar dene");
    return;
  }
  uint8_t hdr[32];
  g_app = fw::AppInfo();
  if (t.read(fw::APP_ADDR, hdr, sizeof hdr)) g_app = fw::parse_app_header(hdr);

  cfg::eui_hex(g_page, g_eui);
  g_old_report = cfg::report_of(g_page);
  g_status = cfg::classify(g_page);
  Serial.printf("ilk 40 bayt:");
  for (size_t i = 0; i < cfg::CONFIG_SIZE; i++) Serial.printf(" %02X", g_page[i]);
  Serial.printf("\n");
  Serial.printf("EUI %s part=%X fw=%d.%d.%d(valid=%d) hist=%08X report=%08X status=%d\n", g_eui, (unsigned)info.part,
                g_app.major, g_app.minor, (int)g_app.rev, (int)g_app.valid, (unsigned)cfg::history_of(g_page),
                (unsigned)g_old_report, (int)g_status);

  // Her durumda cihazi DURMUS BIRAKMA: cekirdegi serbest birak, pinleri birak.
  // Yazma sirasinda yeniden baglanilip tekrar durdurulur ve sayfanin ayni oldugu dogrulanir.
  t.finish(false);

  switch (g_status) {
    case cfg::Status::NEEDS_UPDATE:
    case cfg::Status::ALREADY_TARGET: {
      build_menu();
      if (g_nitems == 0) {
        char cur[24], fwl[24];
        if (g_old_report == cfg::BLANK) snprintf(cur, sizeof cur, "Rapor: bos (1 sa)");
        else snprintf(cur, sizeof cur, "Rapor: %u saat", (unsigned)g_old_report);
        if (g_app.valid) snprintf(fwl, sizeof fwl, "FW %u.%u.%u", g_app.major, g_app.minor, (unsigned)g_app.rev);
        else snprintf(fwl, sizeof fwl, "FW yok/taninmiyor");
        message(TFT_CYAN, "OKUNDU (salt oku)", g_eui, cur, fwl, "Yazma kapali");
        return;
      }
      screen_menu();
      return;
    }
    case cfg::Status::BAD_EUI:
      message(TFT_RED, "TANINMAYAN CIHAZ", g_eui, "EUI beklenen", "70B3D5158FFF..", "degil");
      return;
    case cfg::Status::BAD_APP_KEY:
      message(TFT_RED, "AYAR SAYFASI BOS", g_eui, "AppKey gecersiz", "Yazilmadi");
      return;
    default: {
      char a[24], b[24];
      snprintf(a, sizeof a, "hist=%u", (unsigned)cfg::history_of(g_page));
      snprintf(b, sizeof b, "rapor=%u", (unsigned)g_old_report);
      message(TFT_RED, "BEKLENMEYEN DEGER", g_eui, a, b, "Yazilmadi");
      return;
    }
  }
}

// ---------- Yazma ----------
// Ayar sayfasi (rapor araligi) yazimi; baglanti acik, cekirdek durmus olmali.
static void finish_config(NrfTarget &t, FsBackup &bak, const char *what) {
  wf::Result r = wf::apply(t, bak, g_page);
  switch (r) {
    case wf::Result::OK:
      t.finish(true);  // cihaz yeni ayarla yeniden baslar
      log_line(g_eui, what, g_old_report, cfg::REPORT_TARGET);
      g_done_count++;
      prefs.putUInt("done", g_done_count);
      if (!strcmp(what, "set8")) message(TFT_GREEN, "TAMAM", g_eui, "8 saat yazildi", "ve dogrulandi", "Cihazi cikarin");
      else message(TFT_GREEN, "TAMAM", g_eui, "v4 + 8 saat yazildi", "ve dogrulandi", "Cihazi cikarin");
      return;
    case wf::Result::BACKUP_FAILED:
      t.finish(false);
      message(TFT_RED, "YEDEK ALINAMADI", "Ayar yazilmadi", "(FW yazildi ise", "cihaz calisir)");
      return;
    case wf::Result::WRITE_FAILED_RESTORED:
      t.finish(true);
      message(TFT_ORANGE, "AYAR YAZILAMADI", "Eski ayar geri", "yazildi, dogrulandi", "Tekrar dene");
      return;
    default:
      t.finish(false);
      message(TFT_RED, "KRITIK HATA", g_eui, "Ayar bozuk olabilir", "Cihazi AYIRMA,", "tekrar dene");
      return;
  }
}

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

static void do_action(Act act) {
  show(TFT_YELLOW, "YAZILIYOR...", g_eui, "1-2 dakika surer", "CIKARMAYIN!");
  NrfTarget t;
  NrfInfo info;
  FsBackup bak;
  // Onay beklerken baglanti kopmus olabilir: yeniden baglan, ayni cihaz oldugunu dogrula
  static uint8_t again[cfg::PAGE_SIZE];
  if (!t.connect(info) || !info.unlocked || !info.halted || fw::variant_for_part(info.part) != g_variant ||
      !wf::read_page_stable(t, again) || memcmp(again, g_page, cfg::PAGE_SIZE) != 0) {
    t.finish(false);
    message(TFT_RED, "HATA", "Cihaz degisti/", "baglanti koptu", "Yazilmadi");
    return;
  }

  if (act == Act::SET8) {
    finish_config(t, bak, "set8");
    return;
  }
  if (act == Act::COUNTER0) {
    // v4, acilista GPREGRET==0xA5 gorurse darbe sayacini sifirlar (acilista SW3'e basmakla ayni) ve GPREGRET'i temizler.
    const uint32_t GPREGRET = 0x4000051C;
    uint32_t v = 0;
    if (!t.poke32(GPREGRET, 0xA5) || !t.peek32(GPREGRET, v) || (v & 0xFF) != 0xA5) {
      t.finish(false);
      message(TFT_RED, "HATA", "Komut yazilamadi", "Sayac sifirlanmadi");
      return;
    }
    t.finish(true);  // cihaz yeniden baslar
    delay(2500);     // v4 acilisi: istegi okuyup temizler
    NrfTarget t2;
    NrfInfo i2;
    bool ok = t2.connect(i2);
    uint32_t g = 0xFFFFFFFF;
    if (ok) ok = t2.peek32(GPREGRET, g);
    t2.finish(false);
    log_line(g_eui, "counter0", 0, 0);
    if (ok && (g & 0xFF) == 0) {
      message(TFT_GREEN, "TAMAM", g_eui, "Sayac sifirlandi", "(cihaz onayladi)", "Cihazi cikarin");
    } else {
      message(TFT_ORANGE, "EMIN DEGIL", "Komut yazildi ama", "cihaz onaylamadi.", "Sayaci TTN'den", "kontrol edin");
    }
    return;
  }

  fw::Images im;
  if (!pick_images(act, im)) {
    t.finish(false);
    message(TFT_RED, "HATA", "Bu cip icin imaj", "yok", "Yazilmadi");
    return;
  }
  FsStore store;
  // Referans: cihazda beklenen eski firmware (yedekte yer tasarrufu icin, aynen eski imaj)
  fw::Images ref{g_variant ? img::old_10.name : img::old.name, g_variant ? img::boot_10.p : img::boot.p,
                 g_variant ? img::boot_10.n : img::boot.n, g_variant ? img::old_10.p : img::old.p,
                 g_variant ? img::old_10.n : img::old.n};
  fw::Result r = fw::update(t, store, im, g_eui, ref);
  switch (r) {
    case fw::Result::OK:
      if (act == Act::V4_SET8) {
        finish_config(t, bak, "v4+set8");
        return;
      }
      t.finish(true);  // yeni firmware ile yeniden baslar
      log_line(g_eui, im.name, 0, 0);
      g_done_count++;
      prefs.putUInt("done", g_done_count);
      message(TFT_GREEN, "TAMAM", g_eui, im.name, "yazildi, dogrulandi", "Cihazi cikarin");
      return;
    case fw::Result::STORE_FULL:
      t.finish(false);
      message(TFT_RED, "HAFIZA DOLU", "Yedek icin yer yok", "Cihaza dokunulmadi", "/bak temizle");
      return;
    case fw::Result::BACKUP_FAILED:
      t.finish(false);
      message(TFT_RED, "YEDEK ALINAMADI", "Cihaza dokunulmadi", "Yazilmadi");
      return;
    case fw::Result::WRITE_FAILED_RESTORED:
      t.finish(true);
      message(TFT_ORANGE, "YAZMA BASARISIZ", "Eski firmware geri", "yazildi, dogrulandi", "Tekrar dene");
      return;
    default:
      t.finish(false);
      message(TFT_RED, "KRITIK HATA", g_eui, "Firmware bozuk olabilir", "Cihazi AYIRMA,", "tekrar dene");
      return;
  }
}

void setup() {
  auto cfg_m5 = M5.config();
  M5.begin(cfg_m5);
  M5.Display.setRotation(1);  // yatay 240x135
  M5.Display.setBrightness(80);
  Serial.begin(115200);
  if (!LittleFS.begin(true)) Serial.println("LittleFS baslatilamadi");
  prefs.begin("prog", false);
  g_done_count = prefs.getUInt("done", 0);
  screen_idle();
}

void loop() {
  M5.update();
  bool a = M5.BtnA.wasPressed();   // KEY1
  bool b = M5.BtnB.wasPressed();   // KEY2
  if (a || b) Serial.printf("tus: A=%d B=%d durum=%d\n", a, b, (int)state);

  switch (state) {
    case State::IDLE:
      if (a) do_read();
      break;
    case State::MENU:
      if (a) screen_confirm();
      else if (b) {
        g_sel = (g_sel + 1) % g_nitems;
        screen_menu();
      }
      break;
    case State::CONFIRM:
      if (a) do_action(g_items[g_sel].act);
      else if (b) screen_menu();  // iptal: menuye don, cihaz zaten serbest
      break;
    case State::MESSAGE:
      if (a || b) screen_idle();
      break;
  }
  delay(10);
}
