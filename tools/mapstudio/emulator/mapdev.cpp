// PC stand-in for the Pico: real MapGraph + MapLink, stdin/stdout instead of USB CDC.
// Used to test MapStudio without hardware:  python mapstudio.py --port spawn://./emulator/mapdev
#include "../../../src/anim/anim_map_link.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include <string>
using namespace Anim;

static uint32_t nowMs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }
static void outFn(const char* s, size_t n) { fwrite(s, 1, n, stdout); fflush(stdout); }

struct Host : MapHost {
  MapGraph g; bool on = false; char name[24] = "";
  MapLink* link = nullptr;
  MapGraph& graph() override { return g; }
  bool mapApply(const char* j, size_t len, const char* nm, char* msg, size_t n) override {
    char e[80];
    if (!g.load(j, len, e, sizeof e)) { snprintf(msg, n, "%s", e); return false; }
    on = true; snprintf(name, sizeof name, "%s", nm); link->remember(j, len);
    snprintf(msg, n, "%d blocks, %d wires", g.nodeCount(), g.wireCount()); return true;
  }
  bool mapEnabled() const override { return on; }
  void mapSetEnabled(bool v) override { on = v; }
  const char* mapName() const override { return name; }
  bool mapLoadFile(const char* nm, char* msg, size_t n) override {
    std::string p = std::string("maps/") + nm + ".json"; FILE* f = fopen(p.c_str(), "rb");
    if (!f) { snprintf(msg, n, "no such map"); return false; }
    static char buf[8192]; size_t l = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[l] = 0;
    return mapApply(buf, l, nm, msg, n);
  }
  bool mapWriteFile(const char* nm, const char* t, char* msg, size_t n) override {
    mkdir("maps", 0755); std::string p = std::string("maps/") + nm + ".json"; FILE* f = fopen(p.c_str(), "wb");
    if (!f) { snprintf(msg, n, "cannot write"); return false; }
    fwrite(t, 1, strlen(t), f); fclose(f); snprintf(msg, n, "saved %s", nm); return true;
  }
  int mapList(char names[][24], int max) override {
    int k = 0; DIR* d = opendir("maps"); if (!d) return 0;
    while (dirent* e = readdir(d)) { size_t l = strlen(e->d_name); if (l > 5 && !strcmp(e->d_name + l - 5, ".json") && l - 5 < 24 && k < max) { memcpy(names[k], e->d_name, l - 5); names[k][l - 5] = 0; ++k; } }
    closedir(d); return k;
  }
  uint32_t nowMs() const override { return ::nowMs(); }
  int robot = 1;
  float mapOut(int c) const override { return g.used(c) ? g.value01(c) : 0.5f; }
  size_t robotJson(char* b, size_t cap) override {
    static const char* nm[4] = {"RC8", "SO-ARM", "RC16", "CRSF"};
    size_t k = snprintf(b, cap, "{\"idx\":%d,\"name\":\"%s\",\"presets\":[\"RC8\",\"SO-ARM\",\"RC16\",\"CRSF\"],\"ch\":[", robot, nm[robot]);
    for (int c = 0; c < 16; ++c) k += snprintf(b + k, cap - k, "%s[%d,0,4095]", c ? "," : "", robot == 1 && c < 6 ? 2 : robot == 0 && c < 8 ? 1 : 0);
    return k + snprintf(b + k, cap - k, "]}");
  }
  bool robotSelect(const char* name, char* msg, size_t n) override {
    static const char* nm[4] = {"rc8", "soarm", "rc16", "crsf"};
    for (int i = 0; i < 4; ++i) if (!strcasecmp(name, nm[i]) || (i == 1 && !strcasecmp(name, "SO-ARM"))) { robot = i; snprintf(msg, n, "robot: %s", nm[i]); return true; }
    snprintf(msg, n, "unknown robot '%s'", name); return false;
  }
};

int main() {
  static Host h; static MapLink link(h, outFn, nullptr); h.link = &link;
  fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);
  char line[120]; size_t ll = 0; uint32_t next = nowMs();
  for (;;) {
    uint8_t buf[512]; ssize_t r = read(0, buf, sizeof buf);
    if (r == 0) break;
    for (ssize_t i = 0; i < r; ++i) {
      uint8_t c = buf[i];
      if (link.rawActive()) { link.rawByte(c); continue; }
      if (c == '\r' || c == '\n') {
        if (!ll) continue;
        line[ll] = 0; ll = 0;
        char* argv[12]; int argc = 0; for (char* t = strtok(line, " \t"); t && argc < 12; t = strtok(nullptr, " \t")) argv[argc++] = t;
        if (argc && !strcmp(argv[0], "map")) { if (!link.handle(argc, argv)) outFn("?\r\n", 3); }
        else if (argc) outFn("?\r\n", 3);
        outFn("> ", 2);
      } else if (ll < sizeof line - 1) line[ll++] = (char)c;
    }
    uint32_t t = nowMs();
    while ((int32_t)(t - next) >= 0) {               // 50 Hz station frame
      next += 20;
      if (h.on) { h.g.step(false); for (int c = 0; c < MapGraph::MAX_CH; ++c) if (h.g.used(c)) h.g.setChan(c, h.g.value01(c)); h.g.step(true); }
    }
    link.poll(); usleep(2000);
  }
}
