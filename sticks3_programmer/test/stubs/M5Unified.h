#pragma once
#include <stdint.h>
#define TFT_BLACK 0
#define TFT_WHITE 1
#define TFT_GREEN 2
#define TFT_RED 3
#define TFT_YELLOW 4
#define TFT_CYAN 5
#define TFT_ORANGE 6
struct Disp { void fillScreen(int); void setTextSize(int); void setCursor(int,int); void setTextColor(int,int); void println(const char*); void setRotation(int); void setBrightness(int); };
struct Btn { bool wasPressed(); };
struct M5T { struct cfgT{}; cfgT config(); void begin(cfgT); void update(); Disp Display; Btn BtnA, BtnB; };
extern M5T M5;
