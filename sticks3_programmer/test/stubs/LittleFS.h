#pragma once
#include <stddef.h>
#include <stdint.h>
struct File { operator bool() const; File() {} size_t write(const uint8_t*, size_t); void flush(); void close(); size_t size(); size_t read(uint8_t*, size_t); void printf(const char*, ...) __attribute__((format(printf,2,3))); };
struct FS_T { size_t totalBytes(); size_t usedBytes(); bool begin(bool); bool mkdir(const char*); bool exists(const char*); File open(const char*, const char* = "r"); };
extern FS_T LittleFS;
