// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// M5Stack StickS3 ust baslik (Hat2-Bus, 2x8, 2.54 mm). Numaralandirma M5Stack belgesine gore:
//   sol sutun : 1 GND, 3 EXT_5V, 5 Boot, 7 G1, 9 G8, 11 BAT, 13 3V3_L2, 15 5V_IN
//   sag sutun : 2 G5,  4 G4,     6 G6,   8 G7, 10 G43, 12 G44, 14 G2,    16 G3
// Uc kablo yeter ve birbirine yakin pinlerdir:
//   baslik pin 1  (GND)  -> cihaz J1 pin 6  (GND)
//   baslik pin 2  (G5)   -> cihaz J1 pin 8  (SWCLK)
//   baslik pin 4  (G4)   -> cihaz J1 pin 7  (SWDIO)
// DIKKAT: Cihaz J1 pin sirasi multimetreyle dogrulanmadan baglanmayin (README'ye bakin).
// VCC (J1 pin 5), 5V pinleri ve EXT_5V'ye hicbir sey baglanmaz.
#define SWD_CLK_PIN 5
#define SWD_DIO_PIN 4
