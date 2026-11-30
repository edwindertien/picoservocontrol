#pragma once
// ---------------------------------------------------------------------------
// Animation take: a time-ordered list of (time, channel, value) events.
// No Arduino dependencies — compiled unchanged by the host unit tests.
// ---------------------------------------------------------------------------
#include <stdint.h>
#include <stddef.h>

namespace Anim {

constexpr int      CH          = 16;       // animation channels (16 = PCA9685 outputs = CRSF channels; X-Touch Mini: layer A = 1..8, layer B = 9..16)
constexpr uint16_t VMAX        = 4095;     // value range 0..4095 = native ST3215 / PCA9685 resolution (12 bit)
constexpr int      MAX_EV      = 12000;    // events per take  (12000 * 8 B = 96 KB)
constexpr int      MAX_REC_EV  = 6000;     // events captured in one recording pass
constexpr uint32_t MAX_LEN_MS  = 600000UL; // longest take: 10 minutes
constexpr int      NAME_LEN    = 24;       // base name without extension

struct Ev {
  uint32_t t;      // ms from start of take
  uint8_t  ch;     // 0..CH-1
  uint16_t v;      // 0..VMAX
};

enum class Fmt : uint8_t { Csv, Mid };

struct Take {
  char     name[NAME_LEN + 1] = "";
  Fmt      fmt   = Fmt::Csv;
  uint32_t lenMs = 0;           // explicit end of take (fixes the old "no end marker" problem)
  uint16_t n     = 0;
  Ev*      ev    = nullptr;     // storage of MAX_EV entries, owned by the engine
};

// Byte I/O abstraction so the codecs run on the SD card and in the host tests alike
struct ByteSource { virtual int read() = 0; virtual ~ByteSource() {} };   // -1 = EOF
struct ByteSink   { virtual void write(const uint8_t* p, size_t n) = 0; virtual ~ByteSink() {} };

// CSV  (".csv"):
//   # animation-station v2
//   name,Dragon
//   channels,16      (older files say 8: channels above that count are simply unused)
//   range,4095       <- full-scale value; files without this line are v1 (0..127) and are scaled on load
//   length_ms,12400
//   t_ms,ch,value
//   0,1,2048        <- channel is 1-based, value 0..range
bool parseCsv  (ByteSource& in, Take& t);
void writeCsv  (ByteSink& out, const Take& t);

// Standard MIDI File (".mid"): CC 0..15 (MSB) + CC 32..47 (LSB) = 14-bit animation channel 1..16 (any MIDI channel;
// files with MSB only are read as 7-bit).
// Written as type 0, 500 ticks per quarter note @ 500000 us/qn  => 1 tick = 1 ms.
bool parseMid  (ByteSource& in, Take& t);
void writeMid  (ByteSink& out, const Take& t);

void sortEvents(Take& t);                         // stable sort by time
const char* fmtExt(Fmt f);

} // namespace Anim
