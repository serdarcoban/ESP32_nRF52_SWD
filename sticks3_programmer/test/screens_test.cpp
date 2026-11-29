// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++17 -Wall -Wextra -I../src screens_test.cpp -o screens_test && ./screens_test
// Her ekranda en fazla 8 satir, her satir en fazla 20 karakter, yalniz ASCII.
#include <stdio.h>
#include <string>
#include "screens.h"

static int g_pass = 0, g_fail = 0;
static void check(const char *name, const ui::Screen &s) {
  bool ok = s.n <= ui::ROWS;
  if (!ok) printf("  FAIL %s: %d satir\n", name, s.n);
  for (int i = 0; i < s.n; i++) {
    size_t len = strlen(s.l[i].t);
    if (len > (size_t)ui::COLS) { ok = false; printf("  FAIL %s: satir %d %zu karakter: '%s'\n", name, i + 1, len, s.l[i].t); }
    for (size_t k = 0; k < len; k++)
      if ((unsigned char)s.l[i].t[k] < 32 || (unsigned char)s.l[i].t[k] > 126) { ok = false; printf("  FAIL %s: ASCII disi (satir %d)\n", name, i + 1); }
  }
  ok ? g_pass++ : g_fail++;
}
static void eq(const char *name, const ui::Screen &s, std::initializer_list<const char *> want) {
  bool ok = s.n == (int)want.size();
  int i = 0;
  for (auto w : want) { if (i >= s.n || strcmp(s.l[i].t, w) != 0) ok = false; i++; }
  if (!ok) { printf("  FAIL %s metin farki:\n", name); for (int k = 0; k < s.n; k++) printf("    '%s'\n", s.l[k].t); }
  ok ? g_pass++ : g_fail++;
}

int main() {
  const char *EUI = "70B3D5158FFF0042";
  const char *L3[] = {"v4 yukle", "v3'e geri don", "Yedekler"};
  const char *L2[] = {"v3'e geri don", "Yedekler"};
  const char *L6[] = {"8 saat yaz", "v3'e geri don", "TEST gozcu", "TEST watchdog", "Yedekler", "x"};
  char fwl[32];
  snprintf(fwl, sizeof fwl, "FW %u.%u.%u %s rapor:%u", 1, 0, 0, "v3", 1);

  check("idle", ui::idle());
  check("reading", ui::reading("Baglaniyor 3/3"));
  check("noconn", ui::noconn());
  check("unknown", ui::unknown("nRF52840", "A1B2C3D4E5F60718"));
  check("unknown_bos", ui::unknown("", ""));
  check("blank", ui::blank("nRF52832", "FW 1.0.0 v3"));
  check("weird", ui::weird(EUI, "FW 1.0.0 v3"));
  check("approt", ui::approt());
  check("changed", ui::changed());
  check("info", ui::info(EUI, fwl));
  for (int c = 0; c < 3; c++) check("menu3", ui::menu(EUI, fwl, L3, 3, c));
  for (int c = 0; c < 2; c++) check("menu2", ui::menu(EUI, fwl, L2, 2, c));
  for (int c = 0; c < 6; c++) check("menu6", ui::menu(EUI, fwl, L6, 6, c));
  check("confirm", ui::confirm("v4 yukle + 8 saat", EUI));
  check("confirm2", ui::confirm("v3'e geri don", EUI));
  check("full", ui::full(EUI));
  check("prog0", ui::prog("YEDEK ALINIYOR", EUI, 0, 46));
  check("prog100", ui::prog("GERI YUKLENIYOR", EUI, 90, 90));
  check("e_backup", ui::e_backup(EUI));
  check("e_write", ui::e_write(EUI));
  check("e_crit", ui::e_crit(EUI));
  check("e_cfg", ui::e_cfg(EUI));
  check("e_cfg_only", ui::e_cfg_only(EUI));
  check("done", ui::done(EUI, "FW 1.4.0 v4"));
  check("bk", ui::bk(128, 100));
  check("web", ui::web("STICK-0042", "12345678", 128));
  check("del", ui::del(128));
  check("deleted", ui::deleted());

  // Onaylanan metinler birebir
  eq("menu_v3", ui::menu(EUI, fwl, L3, 3, 0),
     {"70B3D5158FFF0042", "FW 1.0.0 v3 rapor:1", "SECENEKLER:", ">1- v4 yukle", " 2- v3'e geri don", " 3- Yedekler", "A: Enter", "B: Sonraki secenek"});
  eq("menu_v4", ui::menu(EUI, "FW 1.4.0 v4 rapor:8", L2, 2, 0),
     {"70B3D5158FFF0042", "FW 1.4.0 v4 rapor:8", "SECENEKLER:", ">1- v3'e geri don", " 2- Yedekler", "", "A: Enter", "B: Sonraki secenek"});
  eq("done", ui::done(EUI, "FW 1.4.0 v4"),
     {"ISLEM TAMAM", "70B3D5158FFF0042", "FW 1.4.0 v4", "", "Cihaz yeniden", "baslayacak.", "Kabloyu cikar,", "devam icin \"A\""});
  eq("web", ui::web("STICK-0042", "12345678", 12),
     {"WEB AKTIF", "WiFi: STICK-0042", "Sifre: 12345678", "Sayfa acilmazsa:", "http://192.168.4.1", "12 yedek var", "A: Yedekleri SIL", "B: Geri"});
  eq("e_crit", ui::e_crit(EUI),
     {"KRITIK HATA", "70B3D5158FFF0042", "Cihaz CALISMIYOR.", "1- Yeni pil tak", "2- Kabloyu sokup tak", "", "A: Tekrar dene", "B: Cikis"});

  // Cubuk
  char b[32];
  ui::bar_text(b, sizeof b, 0, 10);  eq("bar0", [&] { ui::Screen s; s.add(ui::W, "%s", b); return s; }(), {"[            ] 0%"});
  ui::bar_text(b, sizeof b, 5, 10);  eq("bar50", [&] { ui::Screen s; s.add(ui::W, "%s", b); return s; }(), {"[======      ] 50%"});
  ui::bar_text(b, sizeof b, 10, 10); eq("bar100", [&] { ui::Screen s; s.add(ui::W, "%s", b); return s; }(), {"[============] 100%"});

  // Imlec yesil
  auto m = ui::menu(EUI, fwl, L3, 3, 1);
  bool green = m.l[3].c == ui::W && m.l[4].c == ui::G && m.l[5].c == ui::W;
  green ? g_pass++ : g_fail++;
  if (!green) printf("  FAIL imlec rengi\n");

  printf("%d gecti, %d basarisiz\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
