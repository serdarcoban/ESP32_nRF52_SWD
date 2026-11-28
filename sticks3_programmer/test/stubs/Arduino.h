#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#define HIGH 1
#define LOW 0
#define OUTPUT 1
#define INPUT 0
#define INPUT_PULLUP 2
using std::min;
void pinMode(int, int); void digitalWrite(int, int); int digitalRead(int);
void delay(unsigned long); void delayMicroseconds(unsigned); unsigned long millis();
struct SerialT { void begin(int); void println(const char*); void printf(const char*, ...) __attribute__((format(printf,2,3))); };
extern SerialT Serial;
