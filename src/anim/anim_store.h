#pragma once
#include <Arduino.h>
#include <FS.h>
#include "anim_take.h"

namespace Anim {

constexpr int MAX_FILES = 48;
struct FileEntry { char file[32]; Fmt fmt; };       // "DRAGON.csv"

// Storage of takes (/anim), panels (/panels), mapping graphs (/maps), /wifi.txt and /anim/robot.cfg.
//
// Two disks, same folder layout on both:
//   SD     micro-SD card on SPI1 (preferred: big, and it can be a USB drive on the PC)
//   flash  LittleFS in the Pico's own flash (board_build.filesystem_size): the fallback when there is no card
// begin() picks the SD card when one is found, otherwise flash; use() switches at run time (System menu, CLI "disk use").
//
// Flash writes: erasing / programming flash parks core 1, which runs the PIO-USB host. With a USB device on the
// USB-A port that can upset the device, so writes to flash are refused while one is attached (unless forceFlashWrites).
// Reading flash is always safe. The SD card has no such limit.
enum class Disk : uint8_t { None, Sd, Flash };

class Store {
public:
  bool begin();                                     // mount the SD card (SPI1) and flash; selects SD if present, else flash
  bool mounted() const { return _fs != nullptr; }   // a disk is selected and readable
  void unmount();                                   // release the SD card (USB disk mode); every file operation then fails cleanly
  Disk disk() const { return _disk; }
  const char* diskName() const { return diskName(_disk); }
  static const char* diskName(Disk d) { return d == Disk::Sd ? "SD" : d == Disk::Flash ? "flash" : "none"; }
  bool sdPresent() const { return _sdOk; }
  bool flashPresent() const { return _flashOk; }    // LittleFS mounted (an unformatted flash is formatted on the first write)
  bool use(Disk d);                                 // switch disks (rescans the take list); false if that disk is not there
  bool retrySd();                                   // card inserted after boot: mount it (and select it); false if still no card
  bool flashInfo(size_t& used, size_t& total) const { used = _fUsed; total = _fTotal; return _flashOk; }   // cached: refreshed after every flash write
  bool formatFlash(char* msg, size_t n);            // erase every file in flash
  fs::FS* fs() const { return _fs; }

  // false + reason when a write would fail now (no disk, or flash while a USB-host device is attached)
  bool canWrite(char* why = nullptr, size_t n = 0);
  const char* lastError() const { return _err; }    // why the last save / writeText failed
  static bool forceFlashWrites;                     // CLI "disk force on": write flash even with a USB device attached (test)

  int  scan();                                      // refresh the list, returns count (sorted)
  int  count() const { return _n; }
  const FileEntry& entry(int i) const { return _list[i]; }

  bool load(const FileEntry& e, Take& t);
  bool save(const Take& t);                         // own format; CSV takes on the SD card also get a .mid export
  bool remove(const FileEntry& e);
  void uniqueName(char* out, size_t len);           // TAKE01, TAKE02, ...

  // small text files (panel profiles /panels/*.map, /anim/robot.cfg, /maps/*.json, /wifi.txt)
  int  listPanels(char names[][24], int maxNames);  // file names without path
  int  listMaps(char names[][24], int maxNames);    // /maps/*.json (mapping graphs), file names without path
  bool readText(const char* path, char* buf, size_t cap, size_t& n);
  bool writeText(const char* path, const char* text);
  bool removeText(const char* path);

  static constexpr bool EXPORT_MID = true;
private:
  fs::FS* _fs = nullptr;
  Disk _disk = Disk::None;
  bool _sdOk = false, _flashOk = false;
  char _err[40] = "";
  size_t _fUsed = 0, _fTotal = 0;
  void flashStat();
  int  _n = 0;
  FileEntry _list[MAX_FILES];
  bool mountSd();
  bool mountFlash(bool mayFormat);
  bool writeFile(const char* path, const Take& t, Fmt f);
  int  listDir(const char* dir, const char* ext, char names[][24], int maxNames);
};

} // namespace Anim
