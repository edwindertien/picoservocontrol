#include "anim_disk.h"
#include "../config.h"
#include <Adafruit_TinyUSB.h>
#include <SdFat.h>
#include <SPI.h>
#include <stdio.h>

namespace AnimDisk {
namespace {
Adafruit_USBD_MSC msc;
SdFat   sd;                       // used for the raw card only (cardBegin): no file system mounted by us in this mode
bool    on = false;

int32_t onRead(uint32_t lba, void* buf, uint32_t size)   { SdCard* c = sd.card(); return c && c->readSectors(lba, (uint8_t*)buf, size / 512) ? (int32_t)size : -1; }
int32_t onWrite(uint32_t lba, uint8_t* buf, uint32_t size) { SdCard* c = sd.card(); return c && c->writeSectors(lba, buf, size / 512) ? (int32_t)size : -1; }
void    onFlush()                                         { SdCard* c = sd.card(); if (c) c->syncDevice(); }
}

void init() {
  msc.setID("Animation", "SD card", "1.0");
  msc.setReadWriteCallback(onRead, onWrite, onFlush);
  msc.setCapacity(0, 512);
  msc.setUnitReady(false);                                   // "no medium" until enter()
  msc.begin();
}

bool enter(char* msg, size_t n) {
  if (on) { snprintf(msg, n, "USB disk already active"); return true; }
  SdSpiConfig cfg(HW::SD_CS_PIN, SHARED_SPI, 12000000, &SPI1);
  if (!sd.cardBegin(cfg)) { snprintf(msg, n, "SD card not found (code 0x%02X)", sd.card() ? sd.card()->errorCode() : 0xFF); return false; }
  uint32_t sectors = sd.card()->sectorCount();
  if (!sectors) { snprintf(msg, n, "SD card: unknown size"); return false; }
  msc.setCapacity(sectors, 512);
  msc.setUnitReady(true);
  on = true;
  snprintf(msg, n, "USB disk: %lu MB", (unsigned long)(sectors / 2048));
  return true;
}

bool active() { return on; }
}