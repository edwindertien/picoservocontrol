#pragma once
#include <Arduino.h>
#include "anim_take.h"

namespace Anim {

constexpr int MAX_FILES = 48;
struct FileEntry { char file[32]; Fmt fmt; };       // "DRAGON.csv"

// SD-card storage of takes in /anim  (CSV or Standard MIDI File)
class Store {
public:
  bool begin();                                     // SPI1 + SD mount; creates /anim
  bool mounted() const { return _mounted; }
  void unmount();                                   // release the card (USB disk mode); every file operation then fails cleanly
  int  scan();                                      // refresh the list, returns count (sorted)
  int  count() const { return _n; }
  const FileEntry& entry(int i) const { return _list[i]; }

  bool load(const FileEntry& e, Take& t);
  bool save(const Take& t);                         // own format; CSV takes also get a .mid export
  bool remove(const FileEntry& e);
  void uniqueName(char* out, size_t len);           // TAKE01, TAKE02, ...

  // small text files (panel profiles /panels/*.map, /anim/robot.cfg)
  int  listPanels(char names[][24], int maxNames);  // file names without path
  int  listMaps(char names[][24], int maxNames);    // /maps/*.json (mapping graphs), file names without path
  bool readText(const char* path, char* buf, size_t cap, size_t& n);
  bool writeText(const char* path, const char* text);

  static constexpr bool EXPORT_MID = true;
private:
  bool _mounted = false;
  int  _n = 0;
  FileEntry _list[MAX_FILES];
  bool writeFile(const char* path, const Take& t, Fmt f);
};

} // namespace Anim
