// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ekran metinleri: 20 sutun x 8 satir (240x135, yazi boyutu 2). Donanimdan bagimsiz; bilgisayarda
// test edilir (test/screens_test.cpp): her satir en fazla 20 karakter, en fazla 8 satir.
// Yalniz ASCII (yerlesik font Turkce karakterleri gostermez).
#pragma once
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace ui {

constexpr int COLS = 20;
constexpr int ROWS = 8;

enum Col : uint8_t { W, G, R, Y, C };  // beyaz, yesil, kirmizi, sari, camgobegi

struct Line {
  char t[40] = "";
  Col c = W;
};

struct Screen {
  Line l[ROWS + 2];
  int n = 0;
  // Dolu ekrandan fazlasi eklenirse n yine artar (testte yakalanir), ekranda ilk ROWS satir cizilir.
  void add(Col c, const char *fmt = "", ...) {
    if (n >= ROWS + 2) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(l[n].t, sizeof l[n].t, fmt, ap);
    va_end(ap);
    l[n].c = c;
    n++;
  }
};

inline Screen idle() {
  Screen s;
  s.add(G, "HAZIR");
  s.add(W, "Cihaza baglan,");
  s.add(W, "pil takili olsun");
  s.add(W, "");
  s.add(W, "A: Oku");
  s.add(W, "B: Yedekler");
  return s;
}

inline Screen reading(const char *msg) {
  Screen s;
  s.add(Y, "OKUNUYOR");
  s.add(W, "%s", msg);
  return s;
}

inline Screen noconn() {
  Screen s;
  s.add(R, "BAGLANAMADI");
  s.add(W, "Cihaz cevap vermedi.");
  s.add(W, "Kontrol et:");
  s.add(W, "- Kablo yerinde mi");
  s.add(W, "- Pil takili mi");
  s.add(W, "- Pil bitik olabilir");
  s.add(W, "A: Tekrar dene");
  s.add(W, "B: Geri");
  return s;
}

// chip: ornegin "nRF52840" ya da "" (okunamadi); id: okunan 16 hane ya da "" (okunamadi)
inline Screen unknown(const char *chip, const char *id) {
  Screen s;
  s.add(R, "TANINMAYAN CIHAZ");
  s.add(W, "Bu bizim cihaz gibi");
  s.add(W, "degil.");
  s.add(W, "CIP: %s", chip[0] ? chip : "okunamadi");
  s.add(W, "%s", id[0] ? id : "ID okunamadi");
  s.add(W, "Cihaza DOKUNULMADI.");
  s.add(W, "A: Tekrar dene");
  s.add(W, "B: Geri");
  return s;
}

inline Screen blank(const char *chip, const char *fw) {
  Screen s;
  s.add(R, "AYAR SAYFASI BOS");
  s.add(W, "Cihazin kimligi yok.");
  s.add(W, "CIP: %s", chip);
  s.add(W, "%s", fw);
  s.add(W, "Cihaza DOKUNULMADI.");
  s.add(W, "Serdar'a bildir.");
  s.add(W, "A: Tekrar dene");
  s.add(W, "B: Geri");
  return s;
}

inline Screen weird(const char *eui, const char *fw) {
  Screen s;
  s.add(R, "BEKLENMEYEN DEGER");
  s.add(W, "Ayar sayfasi garip.");
  s.add(W, "%s", eui);
  s.add(W, "%s", fw);
  s.add(W, "Cihaza DOKUNULMADI.");
  s.add(W, "Serdar'a bildir.");
  s.add(W, "A: Tekrar dene");
  s.add(W, "B: Geri");
  return s;
}

inline Screen approt() {
  Screen s;
  s.add(R, "KORUMALI CIHAZ");
  s.add(W, "Cihaz okumaya");
  s.add(W, "kapali (APPROTECT).");
  s.add(W, "Cihaza DOKUNULMADI.");
  s.add(W, "");
  s.add(W, "Serdar'a bildir.");
  s.add(W, "B: Geri");
  return s;
}

// Onay ile yazma arasinda baglanti koptu ya da baska cihaz takildi
inline Screen changed() {
  Screen s;
  s.add(R, "CIHAZ DEGISTI");
  s.add(W, "Baglanti koptu ya");
  s.add(W, "da baska cihaz");
  s.add(W, "takildi.");
  s.add(W, "Cihaza DOKUNULMADI.");
  s.add(W, "");
  s.add(W, "A: Oku");
  s.add(W, "B: Geri");
  return s;
}

// Yalniz okuma surumu: yazma yok
inline Screen info(const char *eui, const char *fw) {
  Screen s;
  s.add(C, "OKUNDU (salt oku)");
  s.add(W, "%s", eui);
  s.add(W, "%s", fw);
  s.add(W, "Yazma kapali");
  s.add(W, "");
  s.add(W, "A: Tamam");
  return s;
}

// Okuma sonrasi menu. labels: n adet secenek; cur: imlec. 3'ten fazlaysa 3'luk pencere kayar.
inline Screen menu(const char *eui, const char *fwline, const char *const *labels, int n, int cur) {
  Screen s;
  s.add(W, "%s", eui);
  s.add(W, "%s", fwline);
  s.add(Y, "SECENEKLER:");
  int first = 0, show = n;
  if (n > 3) {
    show = 3;
    first = cur - 2 < 0 ? 0 : cur - 2;
    if (first > n - 3) first = n - 3;
  }
  for (int i = first; i < first + show; i++) s.add(i == cur ? G : W, "%c%d- %s", i == cur ? '>' : ' ', i + 1, labels[i]);
  if (n < 3) s.add(W, "");
  s.add(W, "A: Enter");
  s.add(W, "B: Sonraki secenek");
  return s;
}

inline Screen confirm(const char *label, const char *eui) {
  Screen s;
  s.add(Y, "ONAY");
  s.add(W, "%s", label);
  s.add(W, "%s", eui);
  s.add(W, "");
  s.add(W, "Kablo+pil takili");
  s.add(W, "A: EVET, YAZ");
  s.add(W, "B: iptal");
  return s;
}

inline Screen full(const char *eui) {
  Screen s;
  s.add(R, "HAFIZA DOLU");
  s.add(W, "%s", eui);
  s.add(W, "");
  s.add(W, "Yedek icin yer yok.");
  s.add(W, "Cihaza DOKUNULMADI.");
  s.add(W, "");
  s.add(W, "A: Yedekler");
  s.add(W, "B: Geri");
  return s;
}

// '[============] 100%' (12 hucre)
inline void bar_text(char *out, size_t n, uint32_t done, uint32_t total) {
  if (total == 0) total = 1;
  if (done > total) done = total;
  int cells = (int)((uint64_t)done * 12 / total);
  int pct = (int)((uint64_t)done * 100 / total);
  char b[16];
  int i = 0;
  for (; i < cells; i++) b[i] = '=';
  for (; i < 12; i++) b[i] = ' ';
  b[12] = 0;
  snprintf(out, n, "[%s] %d%%", b, pct);
}

inline Screen prog(const char *title, const char *eui, uint32_t done, uint32_t total) {
  Screen s;
  char bar[32];
  bar_text(bar, sizeof bar, done, total);
  s.add(Y, "%s", title);
  s.add(W, "%s", eui);
  s.add(W, "");
  s.add(W, "%s", bar);
  s.add(W, "");
  s.add(R, "Kabloyu CEKME!");
  return s;
}

inline Screen e_backup(const char *eui) {
  Screen s;
  s.add(R, "YEDEK ALINAMADI");
  s.add(W, "%s", eui);
  s.add(W, "");
  s.add(W, "Cihaza DOKUNULMADI.");
  s.add(W, "Kablo ve pili");
  s.add(W, "kontrol et.");
  s.add(W, "A: Tekrar dene");
  s.add(W, "B: Geri");
  return s;
}

inline Screen e_write(const char *eui) {
  Screen s;
  s.add(Y, "YAZMA HATASI");
  s.add(W, "%s", eui);
  s.add(W, "");
  s.add(W, "Eski surum GERI");
  s.add(W, "YUKLENDI.");
  s.add(W, "Cihaz eskisi gibi.");
  s.add(W, "A: Tekrar dene");
  s.add(W, "B: Geri");
  return s;
}

inline Screen e_crit(const char *eui) {
  Screen s;
  s.add(R, "KRITIK HATA");
  s.add(W, "%s", eui);
  s.add(W, "Cihaz CALISMIYOR.");
  s.add(W, "1- Yeni pil tak");
  s.add(W, "2- Kabloyu sokup tak");
  s.add(W, "");
  s.add(W, "A: Tekrar dene");
  s.add(W, "B: Cikis");
  return s;
}

// Firmware yazildi ama rapor araligi (8 saat) yazilamadi
inline Screen e_cfg(const char *eui) {
  Screen s;
  s.add(Y, "AYAR YAZILAMADI");
  s.add(W, "%s", eui);
  s.add(W, "Yeni firmware");
  s.add(W, "yazildi ama 8 saat");
  s.add(W, "ayarlanamadi.");
  s.add(W, "");
  s.add(W, "A: Oku");
  s.add(W, "B: Cikis");
  return s;
}

// Yalniz ayar (8 saat) yazilamadi; firmware'e dokunulmadi
inline Screen e_cfg_only(const char *eui) {
  Screen s;
  s.add(Y, "AYAR YAZILAMADI");
  s.add(W, "%s", eui);
  s.add(W, "");
  s.add(W, "Rapor araligi");
  s.add(W, "yazilamadi.");
  s.add(W, "Serdar'a bildir.");
  s.add(W, "A: Oku");
  s.add(W, "B: Cikis");
  return s;
}

inline Screen done(const char *eui, const char *fw) {
  Screen s;
  s.add(G, "ISLEM TAMAM");
  s.add(W, "%s", eui);
  s.add(W, "%s", fw);
  s.add(W, "");
  s.add(W, "Cihaz yeniden");
  s.add(W, "baslayacak.");
  s.add(W, "Kabloyu cikar,");
  s.add(W, "devam icin \"A\"");
  return s;
}

inline Screen bk(int devices, int pct) {
  Screen s;
  s.add(Y, "YEDEKLER");
  s.add(W, "%d cihaz, %%%d dolu", devices, pct);
  s.add(W, "");
  s.add(G, ">1- Hepsini indir");
  s.add(W, "");
  s.add(W, "A: Enter");
  s.add(W, "B: Geri");
  return s;
}

inline Screen web(const char *ssid, const char *pass, int files) {
  Screen s;
  s.add(G, "WEB AKTIF");
  s.add(W, "WiFi: %s", ssid);
  s.add(W, "Sifre: %s", pass);
  s.add(W, "Sayfa acilmazsa:");
  s.add(W, "http://192.168.4.1");
  s.add(W, "%d yedek var", files);
  s.add(W, "A: Yedekleri SIL");
  s.add(W, "B: Geri");
  return s;
}

inline Screen del(int files) {
  Screen s;
  s.add(R, "SILINSIN MI?");
  s.add(W, "%d yedek silinecek.", files);
  s.add(W, "Indirdin mi?");
  s.add(W, "");
  s.add(W, "A: EVET, SIL");
  s.add(W, "B: Iptal");
  return s;
}

inline Screen deleted() {
  Screen s;
  s.add(G, "SILINDI");
  s.add(W, "Hafiza bosaltildi.");
  s.add(W, "");
  s.add(W, "Devam icin \"A\"");
  return s;
}

}  // namespace ui
