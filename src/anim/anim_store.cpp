#include "anim_store.h"
#include "../config.h"
#include <SD.h>
#include <SPI.h>
#include <string.h>
#include <strings.h>

namespace Anim {

namespace {
struct SdSrc : ByteSource { File& f; explicit SdSrc(File& file) : f(file) {} int read() override { return f.read(); } };
struct SdSink : ByteSink  { File& f; bool ok = true; explicit SdSink(File& file) : f(file) {}
  void write(const uint8_t* p, size_t n) override { if (f.write(p, n) != n) ok = false; } };
const char* DIR_PATH = "/anim";

bool endsWithNoCase(const char* s, const char* ext) {
  size_t a = strlen(s), b = strlen(ext); return a >= b && strcasecmp(s + a - b, ext) == 0;
}
}

bool Store::begin() {
  SPI1.setRX(HW::SD_MISO_PIN);
  SPI1.setTX(HW::SD_MOSI_PIN);
  SPI1.setSCK(HW::SD_SCK_PIN);
  _mounted = SD.begin(HW::SD_CS_PIN, SPI1);
  if (_mounted && !SD.exists(DIR_PATH)) SD.mkdir(DIR_PATH);
  if (_mounted) scan();
  return _mounted;
}

void Store::unmount() { if (_mounted) SD.end(false); _mounted = false; _n = 0; }   // keep SPI1 configured: the raw card driver uses it next

int Store::scan() {
  _n = 0;
  if (!_mounted) return 0;
  File dir = SD.open(DIR_PATH);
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
  File f = SD.open(path, FILE_READ);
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
  SD.remove(tmp);
  File f = SD.open(tmp, "w");
  if (!f) return false;
  SdSink sink(f);
  if (fm == Fmt::Mid) writeMid(sink, t); else writeCsv(sink, t);
  f.close();
  if (!sink.ok) { SD.remove(tmp); return false; }
  SD.remove(path);
  return SD.rename(tmp, path);
}

bool Store::save(const Take& t) {
  if (!_mounted) return false;
  char path[56];
  snprintf(path, sizeof path, "%s/%s%s", DIR_PATH, t.name, fmtExt(t.fmt));
  bool ok = writeFile(path, t, t.fmt);
  if (ok && t.fmt == Fmt::Csv && EXPORT_MID) {
    snprintf(path, sizeof path, "%s/%s.mid", DIR_PATH, t.name);
    writeFile(path, t, Fmt::Mid);                   // best effort: DAW-friendly copy
  }
  scan();
  return ok;
}

bool Store::remove(const FileEntry& e) {
  if (!_mounted) return false;
  char path[48]; snprintf(path, sizeof path, "%s/%s", DIR_PATH, e.file);
  bool ok = SD.remove(path);
  if (e.fmt == Fmt::Csv) {                          // also drop the auto-exported twin
    size_t base = strlen(e.file) - 4;
    char twin[48]; snprintf(twin, sizeof twin, "%s/%.*s.mid", DIR_PATH, (int)base, e.file);
    SD.remove(twin);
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

int Store::listPanels(char names[][24], int maxNames) {
  int n = 0;
  if (!_mounted) return 0;
  File dir = SD.open("/panels");
  if (!dir) return 0;
  for (File f = dir.openNextFile(); f && n < maxNames; f = dir.openNextFile()) {
    const char* nm = f.name();
    if (f.isDirectory() || nm[0] == '.' || strlen(nm) >= 24 || !endsWithNoCase(nm, ".map")) continue;
    strcpy(names[n++], nm);
  }
  return n;
}

int Store::listMaps(char names[][24], int maxNames) {
  int n = 0;
  if (!_mounted) return 0;
  File dir = SD.open("/maps");
  if (!dir) return 0;
  for (File f = dir.openNextFile(); f && n < maxNames; f = dir.openNextFile()) {
    const char* nm = f.name();
    if (f.isDirectory() || nm[0] == '.' || strlen(nm) >= 24 || !endsWithNoCase(nm, ".json")) continue;
    strcpy(names[n++], nm);
  }
  return n;
}

bool Store::readText(const char* path, char* buf, size_t cap, size_t& n) {
  n = 0;
  if (!_mounted) return false;
  File f = SD.open(path, FILE_READ);
  if (!f) return false;
  int c;
  while (n < cap - 1 && (c = f.read()) >= 0) buf[n++] = (char)c;
  buf[n] = 0; f.close();
  return true;
}

bool Store::writeText(const char* path, const char* text) {
  if (!_mounted) return false;
  if (!strncmp(path, "/maps/", 6) && !SD.exists("/maps")) SD.mkdir("/maps");
  SD.remove(path);
  File f = SD.open(path, "w");
  if (!f) return false;
  size_t len = strlen(text);
  bool ok = f.write((const uint8_t*)text, len) == len;
  f.close();
  return ok;
}

} // namespace Anim
