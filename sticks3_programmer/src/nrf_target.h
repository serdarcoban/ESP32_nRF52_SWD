// SPDX-License-Identifier: GPL-3.0-or-later
// nRF52 (52810/52832) flash erisimi, SWD uzerinden. Aaron Christophel'in nrf_swd.cpp dosyasindan uyarlandi.
#pragma once
#include "workflow.h"

struct NrfInfo {
  uint32_t idcode = 0;      // SW-DP IDCODE (nRF52: 0x2BA01477)
  bool unlocked = false;    // APPROTECT acik degil -> hata ayiklama arayuzu kullanilabilir
  uint32_t part = 0;        // FICR INFO.PART  (0x52832 / 0x52810)
  uint32_t codepage = 0;    // FICR CODEPAGESIZE (4096 beklenir)
  uint32_t codesize = 0;    // sayfa sayisi
  bool halted = false;
};

class NrfTarget : public wf::Target {
 public:
  // SWD'yi baslatir, cekirdegi durdurur, FICR'yi okur. false: cihaz yanit vermiyor.
  bool connect(NrfInfo &info);
  // Cekirdegi serbest birakir; reset=true ise cihazi resetler. Ardindan SWD pinlerini serbest birakir.
  void finish(bool reset);

  bool read(uint32_t addr, uint8_t *buf, size_t n) override;
  bool erase_page(uint32_t addr) override;
  bool write_words(uint32_t addr, const uint8_t *data, size_t n) override;
  // Tek kelime bellek/register erisimi (RAM, GPREGRET gibi). Flash icin write_words kullanin.
  bool peek32(uint32_t addr, uint32_t &v);
  bool poke32(uint32_t addr, uint32_t v);

 private:
  bool mem_read32(uint32_t addr, uint32_t &v);
  bool mem_write32(uint32_t addr, uint32_t v);
  bool nvmc_wait_ready(uint32_t timeout_ms);
  bool halt_core();
  bool select_ap(bool ctrl_ap);
};
