// SPDX-License-Identifier: GPL-3.0-or-later
// Bit-bang SWD. Aaron Christophel (ATCnetz.de) ESP32_nRF52_SWD (GPL-3.0) sürücüsünden uyarlandı;
// o da scanlime/esp8266-arm-swd çalışmasından esinlenmiştir.
#pragma once
#include <stdint.h>

#define DP_ABORT 0x00
#define DP_IDCODE 0x00
#define DP_CTRLSTAT 0x04
#define DP_SELECT 0x08
#define DP_RDBUFF 0x0c
#define AP_CSW 0x00
#define AP_TAR 0x04
#define AP_DRW 0x0c

void swd_begin();            // pinleri surucu olarak hazirla
void swd_release();          // iki pini de yuksek empedansa birak (cihaz cikarilirken)
uint32_t swd_init();         // hat sifirlama + JTAG->SWD; IDCODE dondurur
bool AP_Write(unsigned addr, uint32_t data);
bool AP_Read(unsigned addr, uint32_t &data);
bool DP_Write(unsigned addr, uint32_t data);
bool DP_Read(unsigned addr, uint32_t &data);
