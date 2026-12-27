#include "anim_store.h"
#include "../config.h"
#include "../drivers/usb_host_engine.h"
#include <SD.h>
#include <LittleFS.h>
#include <SPI.h>
#include <string.h>
#include <strings.h>

namespace Anim {

bool Store::forceFlashWrites = false;

namespace {
struct SdSrc : ByteSource { File& f; explicit SdSrc(File& file) : f(file) {} int read() override { return f.read(); } };
struct SdSink : ByteSink  { File& f; bool ok = true; explicit SdSink(File& file) : f(file) {}
  void write(const uint8_t* p, size_t n) override { if (f.write(p, n) != n) ok = false; } };
const char* DIR_PATH = "/anim";

bool endsWithNoCase(const char* s, const char* ext) {
  size_t a = strlen(s), b = strlen(ext); return a >= b && strcasecmp(s + a - b, ext) == 0;
}
bool flashWriteSafe() { return Store::forceFlashWrites || !usbHost.hasDevice(); }   // flash erase parks core 1 = the USB host
void mkParent(fs::FS& fs, const char* path) {          // FAT needs the folder first (LittleFS makes it itself)
  const char* s = strrchr(path, '/'); if (!s || s == path) return;
  char dir[40]; size_t l = (size_t)(s - path); if (l >= sizeof dir) return;
  memcpy(dir, path, l); dir[l] = 0;
  if (!fs.exists(dir)) fs.mkdir(dir);
}
}

bool Store::mountSd() {
  SPI1.setRX(HW::SD_MISO_PIN);
  SPI1.setTX(HW::SD_MOSI_PIN);
  SPI1.setSCK(HW::SD_SCK_PIN);
  return SD.begin(HW::SD_CS_PIN, SPI1);
}

bool Store::mountFlash(bool mayFormat) {
  if (_flashOk) return true;
  LittleFS.setConfig(LittleFSConfig(false));            // never format behind the user's back while a USB device is attached
  if (LittleFS.begin()) { _flashOk = true; flashStat(); return true; }
  if (!mayFormat || !flashWriteSafe()) return false;
  Serial.println(F("[disk] flash has no file system yet: formatting"));
  _flashOk = LittleFS.format() && LittleFS.begin();
  flashStat();
  return _flashOk;
}

bool Store::begin() {
  _sdOk = mountSd();
  mountFlash(!_sdOk);                                   // an empty flash is formatted at boot only when it is the disk we need (quick: two blocks)
  use(_sdOk ? Disk::Sd : Disk::Flash);
  Serial.printf("[disk] SD %s, flash %s -> using %s\n", _sdOk ? "found" : "none", _flashOk ? "ok" : "not formatted", diskName());
  return mounted();
}

bool Store::use(Disk d) {
  if (d == Disk::Sd && !_sdOk) return false;
  _disk = d;
  _fs = d == Disk::Sd ? (fs::FS*)&SDFS : (d == Disk::Flash && _flashOk) ? (fs::FS*)&LittleFS : nullptr;
  scan();
  return true;
}

bool Store::retrySd() {
  if (!_sdOk) { SD.end(false); _sdOk = mountSd(); }
  return _sdOk && use(Disk::Sd);
}

void Store::unmount() {                                 // keep SPI1 configured: the raw card driver uses it next
  if (_sdOk) SD.end(false);
  _sdOk = false; _fs = nullptr; _disk = Disk::None; _n = 0;
}

void Store::flashStat() {
  _fUsed = _fTotal = 0;
  FSInfo i; if (_flashOk && LittleFS.info(i)) { _fUsed = i.usedBytes; _fTotal = i.totalBytes; }
}

bool Store::formatFlash(char* msg, size_t n) {
  if (!flashWriteSafe()) { snprintf(msg, n, "unplug the USB device first"); return false; }
  if (_flashOk) LittleFS.end();
  _flashOk = false;
  LittleFS.setConfig(LittleFSConfig(false));
  _flashOk = LittleFS.format() && LittleFS.begin();
  flashStat();
  if (_disk == Disk::Flash) use(Disk::Flash);
  snprintf(msg, n, _flashOk ? "flash formatted" : "flash format FAILED");
  return _flashOk;
}

bool Store::canWrite(char* why, size_t n) {
  const char* e = nullptr;
  if (_disk == Disk::None) e = "no SD card or flash";
  else if (_disk == Disk::Flash && !flashWriteSafe()) e = "flash: unplug USB dev";   // <= 21 characters: shown on the OLED
  else if (_disk == Disk::Flash && !_flashOk) { if (mountFlash(true)) use(Disk::Flash); else e = "flash not formatted"; }
  if (e) { snprintf(_err, sizeof _err, "%s", e); if (why && n) snprintf(why, n, "%s", e); return false; }
  return true;
}

int Store::scan() {
  _n = 0;
  if (_disk == Disk::Flash) flashStat();
  if (!_fs) return 0;
  File dir = _fs->open(DIR_PATH, "r");
  if (!dir) return 0;
  for (File f = dir.openNextFile(); f && _n < MAX_FILES; f = dir.openNextFile()) {
    if (f.isDirectory()) continue;
    const char* nm = f.name();
    if (nm[0] == '.' || strlen(nm) >= sizeof(_list[0].file)) continue;
    Fmt fm;
    if (endsWithNoCase(nm, ".csv")) fm = Fmt::Csv;
    else if (endsWithNoCase(nm, ".mid")) fm = Fmt::Mid;
    else continue;
    if ((strlen(nm) - 4) > NAME_LEN) continue;
    strcpy(_list[_n].file, nm); _list[_n].fmt = fm; ++_n;
  }
  for (int i = 0; i < _n; ) {                       // hide the auto-exported .mid next to its .csv
    bool twin = false;
    if (_list[i].fmt == Fmt::Mid) {
      size_t base = strlen(_list[i].file) - 4;
      for (int k = 0; k < _n && !twin; ++k)
        twin = _list[k].fmt == Fmt::Csv && strlen(_list[k].file) - 4 == base && strncasecmp(_list[k].file, _list[i].file, base) == 0;
    }
    if (twin) { _list[i] = _list[--_n]; } else ++i;
  }
  for (int i = 1; i < _n; ++i) {                    // insertion sort, case-insensitive
    FileEntry x = _list[i]; int j = i - 1;
    while (j >= 0 && strcasecmp(_list[j].file, x.file) > 0) { _list[j + 1] = _list[j]; --j; }
    _list[j + 1] = x;
  }
  return _n;
}

bool Store::load(const FileEntry& e, Take& t) {
  char path[48]; snprintf(path, sizeof path, "%s/%s", DIR_PATH, e.file);
  File f = _fs->open(path, "r");
  if (!f) return false;
  t.name[0] = 0;
  SdSrc src(f);
  bool ok = (e.fmt == Fmt::Mid) ? parseMid(src, t) : parseCsv(src, t);
  f.close();
  size_t base = strlen(e.file) - 4;                 // the file name wins over the "name," header
  memcpy(t.name, e.file, base); t.name[base] = 0;
  t.fmt = e.fmt;
  return ok;
}

bool Store::writeFile(const char* path, const Take& t, Fmt fm) {
  char tmp[48]; snprintf(tmp, sizeof tmp, "%s/_tmp.wr", DIR_PATH);
  mkParent(*_fs, tmp);
  _fs->remove(tmp);
  File f = _fs->open(tmp, "w");
  if (!f) { snprintf(_err, sizeof _err, "cannot write %s", diskName()); return false; }
  SdSink sink(f);
  if (fm == Fmt::Mid) writeMid(sink, t); else writeCsv(sink, t);
  f.close();
  if (!sink.ok) { _fs->remove(tmp); snprintf(_err, sizeof _err, "%s full?", diskName()); return false; }
  _fs->remove(path);
  if (!_fs->rename(tmp, path)) { snprintf(_err, sizeof _err, "%s write failed", diskName()); return false; }
  return true;
}

bool Store::save(const Take& t) {
  if (!canWrite()) return false;
  char path[56];
  snprintf(path, sizeof path, "%s/%s%s", DIR_PATH, t.name, fmtExt(t.fmt));
  bool ok = writeFile(path, t, t.fmt);
  if (ok && t.fmt == Fmt::Csv && EXPORT_MID && _disk == Disk::Sd) {   // no .mid twin in flash: space is tight there
    snprintf(path, sizeof path, "%s/%s.mid", DIR_PATH, t.name);
    writeFile(path, t, Fmt::Mid);                   // best effort: DAW-friendly copy
  }
  scan();
  return ok;
}

bool Store::remove(const FileEntry& e) {
  if (!canWrite()) return false;
  char path[48]; snprintf(path, sizeof path, "%s/%s", DIR_PATH, e.file);
  bool ok = _fs->remove(path);
  if (e.fmt == Fmt::Csv) {                          // also drop the auto-exported twin
    size_t base = strlen(e.file) - 4;
    char twin[48]; snprintf(twin, sizeof twin, "%s/%.*s.mid", DIR_PATH, (int)base, e.file);
    _fs->remove(twin);
  }
  scan();
  return ok;
}

void Store::uniqueName(char* out, size_t len) {
  for (int i = 1; i < 100; ++i) {
    snprintf(out, len, "TAKE%02d", i);
    bool taken = false;
    for (int k = 0; k < _n; ++k) {
      size_t base = strlen(_list[k].file) - 4;
      if (base == strlen(out) && strncasecmp(_list[k].file, out, base) == 0) { taken = true; break; }
    }
    if (!taken) return;
  }
  snprintf(out, len, "TAKE%lu", (unsigned long)(millis() % 100000UL));
}

int Store::listDir(const char* path, const char* ext, char names[][24], int maxNames) {
  int n = 0;
  if (!_fs) return 0;
  File dir = _fs->open(path, "r");
  if (!dir || !dir.isDirectory()) return 0;
  for (File f = dir.openNextFile(); f && n < maxNames; f = dir.openNextFile()) {
    const char* nm = f.name();
    if (f.isDirectory() || nm[0] == '.' || strlen(nm) >= 24 || !endsWithNoCase(nm, ext)) continue;
    strcpy(names[n++], nm);
  }
  return n;
}

int Store::listPanels(char names[][24], int maxNames) { return listDir("/panels", ".map", names, maxNames); }
int Store::listMaps(char names[][24], int maxNames)   { return listDir("/maps", ".json", names, maxNames); }

bool Store::readText(const char* path, char* buf, size_t cap, size_t& n) {
  n = 0;
  if (!_fs) return false;
  File f = _fs->open(path, "r");
  if (!f) return false;
  int c;
  while (n < cap - 1 && (c = f.read()) >= 0) buf[n++] = (char)c;
  buf[n] = 0; f.close();
  return true;
}

bool Store::writeText(const char* path, const char* text) {
  if (!canWrite()) return false;
  mkParent(*_fs, path);
  _fs->remove(path);
  File f = _fs->open(path, "w");
  if (!f) { snprintf(_err, sizeof _err, "cannot write %s", diskName()); return false; }
  size_t len = strlen(text);
  bool ok = f.write((const uint8_t*)text, len) == len;
  f.close();
  if (!ok) snprintf(_err, sizeof _err, "%s full?", diskName());
  if (_disk == Disk::Flash) flashStat();
  return ok;
}

bool Store::removeText(const char* path) {
  if (!canWrite()) return false;
  if (!_fs->remove(path)) { snprintf(_err, sizeof _err, "cannot delete (%s)", diskName()); return false; }
  if (_disk == Disk::Flash) flashStat();
  return true;
}

} // namespace Anim
