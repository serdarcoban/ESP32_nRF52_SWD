// SPDX-License-Identifier: GPL-3.0-or-later
//
// StickS3 ile sahada cihaz ayari: bagla -> oku -> dogrula -> (KEY1) 8 saate yaz -> dogrula -> cikar.
// Ekranda yalniz ASCII (Turkce karakter yok; yerlesik font desteklemiyor).
#include <Arduino.h>
#include <M5Unified.h>
#include <LittleFS.h>
#include <Preferences.h>
#include "nrf_target.h"
#include "config_page.h"
#include "workflow.h"

// 0 = yalniz oku (ilk deneme icin varsayilan), 1 = yazmaya izin ver (platformio.ini: -DWRITE_ENABLED=1)
#ifndef WRITE_ENABLED
#define WRITE_ENABLED 0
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

// ---------- Durum ----------
static uint8_t g_page[cfg::PAGE_SIZE];
static char g_eui[17];
static uint32_t g_old_report = 0;
static Preferences prefs;
static uint32_t g_done_count = 0;

enum class State { IDLE, CONFIRM, MESSAGE };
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

static void log_line(const char *eui, uint32_t from, uint32_t to) {
  File f = LittleFS.open("/log.csv", "a");
  if (f) {
    f.printf("%s,%u,%u,%lu\n", eui, (unsigned)from, (unsigned)to, (unsigned long)millis());
    f.close();
  }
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
  if (!info.halted || (info.part != 0x52832 && info.part != 0x52810) || info.codepage != 4096) {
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
  cfg::eui_hex(g_page, g_eui);
  g_old_report = cfg::report_of(g_page);
  cfg::Status s = cfg::classify(g_page);
  Serial.printf("ilk 40 bayt:");
  for (size_t i = 0; i < cfg::CONFIG_SIZE; i++) Serial.printf(" %02X", g_page[i]);
  Serial.printf("\n");
  Serial.printf("EUI %s part=%X hist=%08X report=%08X status=%d\n", g_eui, (unsigned)info.part,
                (unsigned)cfg::history_of(g_page), (unsigned)g_old_report, (int)s);

  switch (s) {
    case cfg::Status::NEEDS_UPDATE: {
      // Onay beklerken cihazi DURMUS BIRAKMA: cekirdegi serbest birak, pinleri birak.
      // Yazma sirasinda yeniden baglanilip tekrar durdurulur ve sayfanin ayni oldugu dogrulanir.
      t.finish(false);
      char cur[24];
      if (g_old_report == cfg::BLANK) snprintf(cur, sizeof cur, "Simdi: bos (1 saat)");
      else snprintf(cur, sizeof cur, "Simdi: %u saat", (unsigned)g_old_report);
#if WRITE_ENABLED
      show(TFT_CYAN, "OKUNDU", g_eui, cur, "A: 8 SAATE YAZ", "B: iptal");
      state = State::CONFIRM;
#else
      {
        char h[24];
        if (cfg::history_of(g_page) == cfg::BLANK) snprintf(h, sizeof h, "Kayit: bos (1 sa)");
        else snprintf(h, sizeof h, "Kayit: %u sn", (unsigned)cfg::history_of(g_page));
        message(TFT_CYAN, "OKUNDU (salt oku)", g_eui, cur, h, "Yazma kapali");
      }
#endif
      return;
    }
    case cfg::Status::ALREADY_TARGET:
      t.finish(false);
      message(TFT_GREEN, "ZATEN 8 SAAT", g_eui, "Yazma gerekmiyor", "Cihazi cikarin");
      return;
    case cfg::Status::BAD_EUI:
      t.finish(false);
      message(TFT_RED, "TANINMAYAN CIHAZ", g_eui, "EUI beklenen", "70B3D5158FFF..", "degil");
      return;
    case cfg::Status::BAD_APP_KEY:
      t.finish(false);
      message(TFT_RED, "AYAR SAYFASI BOS", g_eui, "AppKey gecersiz", "Yazilmadi");
      return;
    default: {
      char a[24], b[24];
      snprintf(a, sizeof a, "hist=%u", (unsigned)cfg::history_of(g_page));
      snprintf(b, sizeof b, "rapor=%u", (unsigned)g_old_report);
      t.finish(false);
      message(TFT_RED, "BEKLENMEYEN DEGER", g_eui, a, b, "Yazilmadi");
      return;
    }
  }
}

// ---------- Yazma ----------
static void do_write() {
  show(TFT_YELLOW, "YAZILIYOR...", g_eui, "", "CIKARMAYIN!");
  NrfTarget t;
  NrfInfo info;
  FsBackup bak;
  // Onay beklerken baglanti kopmus olabilir: yeniden baglan ve sayfanin ayni oldugunu dogrula
  static uint8_t again[cfg::PAGE_SIZE];
  if (!t.connect(info) || !info.unlocked || !info.halted || !wf::read_page_stable(t, again) ||
      memcmp(again, g_page, cfg::PAGE_SIZE) != 0) {
    t.finish(false);
    message(TFT_RED, "HATA", "Cihaz degisti/", "baglanti koptu", "Yazilmadi");
    return;
  }
  wf::Result r = wf::apply(t, bak, g_page);
  switch (r) {
    case wf::Result::OK: {
      t.finish(true);  // cihaz yeni ayarla yeniden baslar
      log_line(g_eui, g_old_report, cfg::REPORT_TARGET);
      g_done_count++;
      prefs.putUInt("done", g_done_count);
      message(TFT_GREEN, "TAMAM", g_eui, "8 saat yazildi", "ve dogrulandi", "Cihazi cikarin");
      return;
    }
    case wf::Result::BACKUP_FAILED:
      t.finish(false);
      message(TFT_RED, "YEDEK ALINAMADI", "Cihaza dokunulmadi", "Yazilmadi");
      return;
    case wf::Result::WRITE_FAILED_RESTORED:
      t.finish(true);
      message(TFT_ORANGE, "YAZMA BASARISIZ", "Eski ayar geri", "yazildi, dogrulandi", "Tekrar dene");
      return;
    default:
      t.finish(false);
      message(TFT_RED, "KRITIK HATA", g_eui, "Ayar bozuk olabilir", "Cihazi AYIRMA,", "tekrar dene");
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
    case State::CONFIRM:
      if (a) do_write();
      else if (b) screen_idle();  // iptal: cihaz zaten serbest
      break;
    case State::MESSAGE:
      if (a || b) screen_idle();
      break;
  }
  delay(10);
}
