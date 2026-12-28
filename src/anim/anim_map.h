#pragma once
// ---------------------------------------------------------------------------
// Anim::MapGraph — real-time runtime of the mapping editor's mapping.json.
//
// A graph of small blocks (sources, filters, mappings, IK, outputs) that turns
// control inputs into servo channel values.  Evaluated once per 20 ms frame.
// No Arduino calls, no heap, fixed memory: the same file is compiled on the PC
// for the parity test against the editor (tools/mapping_editor.html).
//
// Signals are floats 0..1.  An out.ch block converts to the station's 12-bit
// logical range (min..max, default 0..4095).
//
// Two evaluation stages, derived automatically from the wiring:
//   early : blocks that do NOT depend on an in.chan block.  Their out.ch values
//           are fed to the engine as live input (so they can be armed/recorded).
//   late  : blocks downstream of in.chan (the engine's output for that channel,
//           i.e. recorded playback or live).  Their out.ch values replace the
//           engine output after it has been mixed -> overlays such as breathing
//           on top of playback, without touching the recording.
// ---------------------------------------------------------------------------
#include <stdint.h>
#include <stddef.h>

namespace Anim {

class MapGraph {
public:
  static constexpr int MAX_NODES = 40;
  static constexpr int MAX_WIRES = 80;
  static constexpr int MAX_CH    = 16;
  static constexpr int POOL      = 640;           // floats of delay memory shared by all delay / anticipation blocks
  enum Kind : uint8_t { CC = 0, NOTE = 1, AXIS = 2, BTN = 3 };

  bool load(const char* json, size_t len, char* err, size_t errN);   // parse + compile into the idle bank; on failure the running graph is untouched
  void clear();
  bool active() const { return _b[_cur].n > 0; }
  int  nodeCount() const { return _b[_cur].n; }
  void reset();                                   // clear all filter state (keeps the graph)

  void resetHolds();                              // fx.hold blocks back to their start value

  // --- inputs ---
  void feedControl(uint8_t kind, uint8_t ch, uint8_t num, float v01);   // ch 1..16 for CC/NOTE, 0 when not applicable
  bool setInput(const char* id, float v);         // direct, by block id (CLI / tests)
  bool knobValue(uint8_t kind, uint8_t num, float& v01) const;   // current value of the first knob bound to kind/num (any MIDI channel); false if none
  void setChan(int ch0, float v01);               // engine output of channel ch0 (0-based), normalised; feeds in.chan blocks

  // --- evaluation ---
  void step(bool late);

  // --- outputs (0-based channel) ---
  bool used(int ch0) const { return ch0 >= 0 && ch0 < MAX_CH && _b[_cur].out[ch0].used; }
  bool isLate(int ch0) const { return used(ch0) && _b[_cur].out[ch0].late; }
  float value01(int ch0) const { return _b[_cur].out[ch0].v; }
  int   ticks(int ch0) const;                     // min + v*(max-min)

  // --- introspection (CLI "map show") ---
  const char* nodeId(int i) const;
  const char* nodeType(int i) const;
  bool  nodeLate(int i) const;
  int   nodeOuts(int i, float* v, int max) const;
  int   wireCount() const { return _b[_cur].nw; }
  // live tuning without a reload: sets one numeric / option parameter of a running block (state is kept).
  // Not possible for the delay length of fx.delay / fx.anticipate and for out.ch settings -> returns false, send the whole graph instead.
  bool setParam(const char* id, const char* key, const char* value, char* err, size_t errN);
  // wiring + type of a block input, for the editor (value shown next to an input port)
  const char* nodeIdAt(int i) const { return nodeId(i); }

private:
  struct Node {
    uint8_t type = 0;
    char    id[12] = {0};
    float   p[6] = {0};
    const float* src[2] = {nullptr, nullptr};     // wired input -> producing output; null = default
    float   dflt[2] = {0, 0};
    float   out[3] = {0, 0, 0};
    float   inVal = 0.5f;                         // value of a knob / chan block
    uint8_t bindKind = 255, bindCh = 0, bindNum = 0;   // 255 = no binding
    bool    late = false;
    bool    init = false;
    float   s[4] = {0, 0, 0, 0};                  // filter state
    uint32_t rng = 1;
    uint16_t off = 0, size = 0, head = 0, cnt = 0;   // delay ring in the pool
  };
  struct OutCh { bool used = false, late = false; float v = 0.5f; int16_t mn = 0, mx = 4095; };
  struct Bank {                                   // two banks: a new graph is built in the idle one and swapped in only when it is valid
    Node   nd[MAX_NODES];
    uint8_t ord[MAX_NODES];                       // evaluation order (topological)
    int    n = 0, nw = 0;
    float  pool[POOL];
    OutCh  out[MAX_CH];
  };
  Bank   _b[2];
  uint8_t _cur = 0;
  float  _chan[MAX_CH];

  void clearBank(Bank& b);
  void resetBank(Bank& b);
  void evalNode(Bank& b, Node& n);
  float rnd(Node& n);
};

} // namespace Anim
