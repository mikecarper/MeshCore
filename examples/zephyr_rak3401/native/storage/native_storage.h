#pragma once

#include <Adafruit_LittleFS.h>

extern Adafruit_LittleFS InternalFS;
extern Adafruit_LittleFS ExtraFS;

/* Call before DataStore::begin(). Both volumes must already exist. */
extern "C" int native_storage_init(void);
extern "C" int native_storage_sync(void);
