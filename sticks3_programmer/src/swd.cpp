// SPDX-License-Identifier: GPL-3.0-or-later
// Bkz. swd.h
#include <Arduino.h>
#include "swd.h"
#include "pins.h"

static bool turn_state = 0;

static bool calculate_parity(uint32_t v) {
  v = (v & 0xFFFF) ^ (v >> 16);
  v = (v & 0xFF) ^ (v >> 8);
  v = (v & 0xF) ^ (v >> 4);
  v = (v & 0x3) ^ (v >> 2);
  v = (v & 0x1) ^ (v >> 1);
  return v;
}

static void swd_turn(bool WorR) {  // 1 = yaz, 0 = oku
  digitalWrite(SWD_DIO_PIN, HIGH);
  pinMode(SWD_DIO_PIN, INPUT_PULLUP);
  digitalWrite(SWD_CLK_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(SWD_CLK_PIN, HIGH);
  delayMicroseconds(2);
  if (WorR) pinMode(SWD_DIO_PIN, OUTPUT);
  turn_state = WorR;
}

static void swd_write(uint32_t in_data, uint8_t bits) {
  if (turn_state == 0) swd_turn(1);
  while (bits--) {
    digitalWrite(SWD_DIO_PIN, in_data & 1);
    digitalWrite(SWD_CLK_PIN, LOW);
    delayMicroseconds(2);
    in_data >>= 1;
    digitalWrite(SWD_CLK_PIN, HIGH);
    delayMicroseconds(2);
  }
}

static uint32_t swd_read(uint8_t bits) {
  uint32_t out_data = 0, input_bit = 1;
  if (turn_state == 1) swd_turn(0);
  while (bits--) {
    if (digitalRead(SWD_DIO_PIN)) out_data |= input_bit;
    digitalWrite(SWD_CLK_PIN, LOW);
    delayMicroseconds(2);
    input_bit <<= 1;
    digitalWrite(SWD_CLK_PIN, HIGH);
    delayMicroseconds(2);
  }
  return out_data;
}

static bool swd_transfer(unsigned port_address, bool APorDP, bool RorW, uint32_t &data) {
  bool parity = APorDP ^ RorW ^ ((port_address >> 2) & 1) ^ ((port_address >> 3) & 1);
  uint8_t req = (1 << 0) | (APorDP << 1) | (RorW << 2) | ((port_address & 0xC) << 1) | (parity << 5) | (1 << 7);
  swd_write(req, 8);
  if (swd_read(3) == 1) {  // ACK = OK
    if (RorW) {
      data = swd_read(32);
      if (swd_read(1) == calculate_parity(data)) {
        swd_write(0, 1);
        return true;
      }
    } else {
      swd_write(data, 32);
      swd_write(calculate_parity(data), 1);
      swd_write(0, 1);
      return true;
    }
  }
  swd_write(0, 32);
  return false;
}

void swd_begin() {
  pinMode(SWD_CLK_PIN, OUTPUT);
  digitalWrite(SWD_CLK_PIN, HIGH);
  pinMode(SWD_DIO_PIN, INPUT_PULLUP);
  turn_state = 0;
}

void swd_release() {
  pinMode(SWD_CLK_PIN, INPUT);
  pinMode(SWD_DIO_PIN, INPUT);
  turn_state = 0;
}

uint32_t swd_init() {
  swd_write(0xffffffff, 32);
  swd_write(0xffffffff, 32);
  swd_write(0xe79e, 16);  // JTAG -> SWD
  swd_write(0xffffffff, 32);
  swd_write(0xffffffff, 32);
  swd_write(0, 32);
  swd_write(0, 32);
  uint32_t idcode = 0;
  DP_Read(DP_IDCODE, idcode);
  return idcode;
}

#define RETRY_LOOP(call)            \
  for (uint8_t retry = 15; retry; retry--) { \
    if (call) return true;          \
  }                                 \
  return false;

bool AP_Write(unsigned addr, uint32_t data) { RETRY_LOOP(swd_transfer(addr, 1, 0, data)) }
bool AP_Read(unsigned addr, uint32_t &data) { RETRY_LOOP(swd_transfer(addr, 1, 1, data)) }
bool DP_Write(unsigned addr, uint32_t data) { RETRY_LOOP(swd_transfer(addr, 0, 0, data)) }
bool DP_Read(unsigned addr, uint32_t &data) { RETRY_LOOP(swd_transfer(addr, 0, 1, data)) }
