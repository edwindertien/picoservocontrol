#pragma once
// ---------------------------------------------------------------------------
// Anim::MapLink — machine-readable side of the "map" serial command, used by the
// MapStudio PC application (tools/mapstudio).  Portable: no Arduino calls, so the
// same code runs in the PC emulator (tools/mapstudio/emulator) used for testing.
//
// Every reply is ONE line that starts with '@' followed by a JSON object, so a PC can
// pick them out of the normal CLI text (echo, prompt):
//
//   map info                 -> @{"proto":1,"on":1,"name":"..","nodes":N,"wires":M,"watch":0,"hz":20}
//   map put <nbytes>         -> (device now reads exactly <nbytes> raw bytes, 3 s inactivity timeout)
//                               then @{"ok":true,"msg":"9 blocks, 7 wires"} or @{"ok":false,"err":".."}
//                               a bad graph is rejected and the running graph keeps running
//   map get                  -> @{"graph":{...}}            (last uploaded / loaded graph; null if none)
//   map watch on [hz] | off  -> @{"ok":true}; then @{"w":1,"t":ms,"on":1,"n":{"id":[out..]},"c":[v|null x8]}
//                               at hz (1..50, default 20); frames are dropped when the USB buffer is full
//   map param <id> <key> <v> -> change one parameter of a running block, state is kept
//   map set <id> <0..1>      -> drive a knob / channel block directly
//   map robot [name]         -> @{"robot":{...}} (selected robot + presets + per-channel target/range); with a name: select it
//   map on | off | load <name> | save <name> | ls
// watch frames also carry "o":[16 values 0..1] = the commanded position of every channel (for the 3D arm view)
// ---------------------------------------------------------------------------
#include <stdint.h>
#include <stddef.h>
#include "anim_map.h"

namespace Anim {

struct MapHost {
  virtual MapGraph& graph() = 0;
  virtual bool mapApply(const char* json, size_t len, const char* name, char* msg, size_t n) = 0;   // transactional load + enable
  virtual bool mapEnabled() const = 0;
  virtual void mapSetEnabled(bool on) = 0;
  virtual const char* mapName() const = 0;
  virtual bool mapLoadFile(const char* name, char* msg, size_t n) = 0;                              // /maps/<name>.json
  virtual bool mapWriteFile(const char* name, const char* text, char* msg, size_t n) = 0;
  virtual int  mapList(char names[][24], int max) = 0;
  virtual uint32_t nowMs() const = 0;
  virtual float mapOut(int c) const = 0;                                                             // engine output of channel c, 0..1 (what the robot is commanded)
  virtual size_t robotJson(char* buf, size_t cap) = 0;                                               // {"idx":1,"name":..,"presets":[..],"ch":[[tgt,lo,hi]..]}
  virtual bool robotSelect(const char* name, char* msg, size_t n) = 0;
protected:
  ~MapHost() {}
};

class MapLink {
public:
  typedef void   (*Out)(const char* s, size_t n);
  typedef size_t (*Space)();                      // bytes that can be written without blocking (null = unlimited)
  static constexpr size_t TXT = 8192;

  MapLink(MapHost& h, Out out, Space space = nullptr) : _h(h), _out(out), _space(space) {}

  bool handle(int argc, char** argv);             // argv[0] is "map"; true if the sub-command belongs to the link
  bool rawActive() const { return _rawLeft > 0; }
  void rawByte(uint8_t c);                        // while rawActive(): every received byte goes here
  void poll();                                    // every loop: watch stream, upload timeout
  void remember(const char* json, size_t len);    // text of the graph that is now running (after any successful load)
  // used by other transports (Wi-Fi page, anim_web.cpp) so that serial and Wi-Fi share one graph text
  const char* text(size_t& n) const { n = _txtLen; return _txt; }
  bool   setParam(const char* id, const char* key, const char* value, char* msg, size_t n);   // live tuning + keeps the text in step
  size_t frame(char* buf, size_t cap);            // one watch frame as '@'-less JSON line without CRLF; 0 if it does not fit

private:
  MapHost& _h; Out _out; Space _space;
  char   _txt[TXT]; size_t _txtLen = 0;           // running graph, as text
  char   _in[TXT];  size_t _inLen = 0, _rawLeft = 0; uint32_t _rawT = 0;
  bool   _watch = false; uint16_t _hz = 20; uint32_t _lastW = 0;
  char   _line[2600];

  void say(const char* s);
  void ok(const char* msg = nullptr);
  void err(const char* msg);
  void emitWatch();
  void patchText(const char* id, const char* key, const char* value);   // keep the remembered text in step with 'map param'
};

} // namespace Anim
