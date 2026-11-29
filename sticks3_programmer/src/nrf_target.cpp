// SPDX-License-Identifier: GPL-3.0-or-later
#include <Arduino.h>
#include "nrf_target.h"
#include "swd.h"

#define NVMC_READY 0x4001E400u
#define NVMC_CONFIG 0x4001E504u
#define NVMC_ERASEPAGE 0x4001E508u
#define DHCSR 0xE000EDF0u
#define CTRL_AP_RESET 0x00
#define CTRL_AP_APPROTECTSTATUS 0x0c
#define CSW_32BIT_SINGLE 0xA2000002u
#define CSW_32BIT_AUTOINC 0xA2000012u

bool NrfTarget::select_ap(bool ctrl_ap) { return DP_Write(DP_SELECT, ctrl_ap ? 0x01000000 : 0x00000000); }

bool NrfTarget::mem_read32(uint32_t addr, uint32_t &v) {
  uint32_t tmp = 0;
  bool ok = AP_Write(AP_TAR, addr);
  ok &= AP_Read(AP_DRW, tmp);
  ok &= DP_Read(DP_RDBUFF, tmp);
  ok &= DP_Read(DP_RDBUFF, tmp);
  v = tmp;
  return ok;
}

bool NrfTarget::mem_write32(uint32_t addr, uint32_t v) {
  uint32_t tmp = 0;
  bool ok = AP_Write(AP_TAR, addr);
  ok &= AP_Write(AP_DRW, v);
  ok &= DP_Read(DP_RDBUFF, tmp);
  return ok;
}

bool NrfTarget::nvmc_wait_ready(uint32_t timeout_ms) {
  uint32_t t0 = millis(), v = 0;
  while (true) {
    if (mem_read32(NVMC_READY, v) && (v & 1)) return true;
    if (millis() - t0 > timeout_ms) return false;
  }
}

bool NrfTarget::halt_core() {
  AP_Write(AP_CSW, CSW_32BIT_SINGLE);
  for (int i = 0; i < 3; i++) mem_write32(DHCSR, 0xA05F0003);  // C_DEBUGEN | C_HALT
  uint32_t v = 0;
  for (int i = 0; i < 20; i++) {
    if (mem_read32(DHCSR, v) && (v & (1u << 17))) return true;  // S_HALT
    delay(1);
  }
  return false;
}

bool NrfTarget::connect(NrfInfo &info) {
  swd_begin();
  info.idcode = swd_init();
  uint32_t tmp = 0;
  DP_Write(DP_ABORT, 0x1e);
  DP_Write(DP_CTRLSTAT, 0x50000000);  // debug ve sistem guc istegi
  DP_Read(DP_RDBUFF, tmp);
  if (info.idcode != 0x2BA01477) return false;

  // APPROTECT: CTRL-AP APPROTECTSTATUS bit0 = 1 -> korumasiz
  select_ap(true);
  uint32_t st = 0;
  AP_Read(CTRL_AP_APPROTECTSTATUS, st);
  DP_Read(DP_RDBUFF, st);
  DP_Read(DP_RDBUFF, st);
  select_ap(false);
  info.unlocked = (st & 1);
  if (!info.unlocked) return true;  // baglandi ama okunamaz; ust katman bildirir

  info.halted = halt_core();
  mem_read32(0x10000100, info.part);       // INFO.PART
  mem_read32(0x10000010, info.codepage);   // CODEPAGESIZE
  mem_read32(0x10000014, info.codesize);   // CODESIZE
  return true;
}

void NrfTarget::finish(bool reset) {
  AP_Write(AP_CSW, CSW_32BIT_SINGLE);
  mem_write32(DHCSR, 0xA05F0000);  // durdurmayi ve hata ayiklama etkinligini kapat
  if (reset) {
    select_ap(true);
    AP_Write(CTRL_AP_RESET, 1);
    uint32_t tmp;
    DP_Read(DP_RDBUFF, tmp);
    delay(100);
    AP_Write(CTRL_AP_RESET, 0);
    DP_Read(DP_RDBUFF, tmp);
    select_ap(false);
  }
  swd_release();
}

bool NrfTarget::read(uint32_t addr, uint8_t *buf, size_t n) {
  if ((addr & 3) || (n & 3)) return false;
  size_t words = n / 4;
  size_t done = 0;
  while (done < words) {
    size_t chunk = min<size_t>(256, words - done);  // TAR otomatik artisi 1 KB sinirinda guvenli
    if (!AP_Write(AP_CSW, CSW_32BIT_AUTOINC)) return false;
    if (!AP_Write(AP_TAR, addr + done * 4)) return false;
    uint32_t w = 0;
    if (!AP_Read(AP_DRW, w)) return false;  // ilk okuma: onceki degeri dondurur, atilir
    for (size_t i = 0; i < chunk; i++) {
      if (!AP_Read(AP_DRW, w)) return false;
      memcpy(buf + (done + i) * 4, &w, 4);  // hizasiz tampon guvenli
    }
    done += chunk;
  }
  AP_Write(AP_CSW, CSW_32BIT_SINGLE);
  uint32_t tmp;
  DP_Read(DP_RDBUFF, tmp);
  DP_Read(DP_RDBUFF, tmp);
  return true;
}

bool NrfTarget::erase_page(uint32_t addr) {
  if (addr & 0xFFF) return false;
  AP_Write(AP_CSW, CSW_32BIT_SINGLE);
  bool ok = mem_write32(NVMC_CONFIG, 2) && nvmc_wait_ready(100);  // erase etkin
  ok = ok && mem_write32(NVMC_ERASEPAGE, addr) && nvmc_wait_ready(500);
  bool off = mem_write32(NVMC_CONFIG, 0) && nvmc_wait_ready(100);
  return ok && off;
}

bool NrfTarget::write_words(uint32_t addr, const uint8_t *data, size_t n) {
  if ((addr & 3) || (n & 3)) return false;
  AP_Write(AP_CSW, CSW_32BIT_SINGLE);
  if (!(mem_write32(NVMC_CONFIG, 1) && nvmc_wait_ready(100))) return false;  // yazma etkin
  bool ok = true;
  for (size_t i = 0; i < n && ok; i += 4) {
    uint32_t w;
    memcpy(&w, data + i, 4);
    ok = mem_write32(addr + i, w) && nvmc_wait_ready(20);
  }
  bool off = mem_write32(NVMC_CONFIG, 0) && nvmc_wait_ready(100);
  return ok && off;
}

bool NrfTarget::peek32(uint32_t addr, uint32_t &v) {
  AP_Write(AP_CSW, CSW_32BIT_SINGLE);
  return mem_read32(addr, v);
}

bool NrfTarget::poke32(uint32_t addr, uint32_t v) {
  AP_Write(AP_CSW, CSW_32BIT_SINGLE);
  return mem_write32(addr, v);
}
