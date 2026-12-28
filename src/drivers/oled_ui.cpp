#include "oled_ui.h"
#include "persist.h"
#include <stdio.h>

#if defined(OLED_PAN)
// compact single-screen layouts for the 128x32 panel (defined at the end of this file)
static void cLive(_OLED_CLASS& g, uint8_t id, int target, int actual, bool trq, int minL, int maxL, int posMin, int posMax, float span, int speed, int acc, int sel, bool editing);
static void cInfo(_OLED_CLASS& g, uint8_t id, int pos, int voltRaw, int tempC, bool online, int status, int loadPct, int mA, int page);
static void cConfirm(_OLED_CLASS& g, const char* tab, const char* l0, const char* l1, const char* l2, int sel);
#endif

#if defined(OLED_PAN)
OledUi::OledUi(uint16_t w, uint16_t h, TwoWire* wire, uint8_t addr)
    : _real(_OLED_CTOR(w, h, wire)), _display(&_real), _addr(addr) {}
#else
OledUi::OledUi(uint16_t w, uint16_t h, TwoWire* wire, uint8_t addr)
    : _display(_OLED_CTOR(w, h, wire)), _addr(addr) {}
#endif

bool OledUi::begin() {
#if defined(DISPLAY_SSD1306)
  if (!_display.begin(SSD1306_SWITCHCAPVCC, _addr)) return false;
#else
  if (!_display.begin(_addr, true)) return false;
#endif
  _display.setRotation(_rotation);
  _display.clearDisplay();
  _display.setTextColor(_OLED_COLOR_ON);
  _display.setTextWrap(false);
  _display.cp437(true);
  _display.display();
  return true;
}

void OledUi::clear() {
  _display.clearDisplay();
  _display.display();
}

void OledUi::splash(const String& l1, const String& l2, const String& l3) {
  _display.clearDisplay();
  _display.setTextSize(1);
  _display.setCursor(0, 0);
  _display.println(l1);
  if (l2.length()) _display.println(l2);
  if (l3.length()) _display.println(l3);
  _display.display();
}

void OledUi::header(const char* title) {
  _display.clearDisplay();
  _display.setTextSize(1);
  _display.setCursor(0, 0);
  _display.println(title);
  _display.drawLine(0, 9, 127, 9, _OLED_COLOR_ON);
}

void OledUi::headerWithRight(const char* title, const char* rightText) {
  _display.clearDisplay();
  _display.setTextSize(1);

  _display.setCursor(0, 0);
  _display.print(title);

  if (rightText && rightText[0] != '\0') {
    int16_t x1, y1;
    uint16_t w, h;
    _display.getTextBounds(rightText, 0, 0, &x1, &y1, &w, &h);
    int x = 127 - (int)w;
    if (x < 0) x = 0;
    _display.setCursor(x, 0);
    _display.print(rightText);
  }

  _display.drawLine(0, 9, 127, 9, _OLED_COLOR_ON);
}

void OledUi::footer(const char* text) {
  if (!text) return;
  _display.drawLine(0, 55, 127, 55, _OLED_COLOR_ON);
  _display.setCursor(0, 57);
  _display.print(text);
}

void OledUi::drawSelectionMarker(int rowY, bool editing) {
#if defined(OLED_PAN)
  _display.markFocus(rowY);
#endif
  _display.setCursor(0, rowY);
  _display.print(editing ? "*" : ">");
}

float OledUi::posToDeg(int pos) {
  return 360.0f * ((float)pos / 4095.0f); // kept for non-live-control use
}

void OledUi::printDegreeSymbol() {
  _display.write((uint8_t)248);
}

void OledUi::printAngleFromPos(int pos) {
  _display.print(posToDeg(pos), 1);
  printDegreeSymbol();
}

void OledUi::printVoltageFromRaw(int raw) {
  if (raw < 0) {
    _display.print("---");
    return;
  }
  float volts = raw / 10.0f;
  _display.print(volts, 1);
  _display.print("V");
}

void OledUi::drawPositionBar(int targetPos,
                             int actualPos,
                             int minLimit,
                             int maxLimit,
                             int posMin,
                             int posMax,
                             int x,
                             int y,
                             int w,
                             int h) {
  if (minLimit < posMin) minLimit = posMin;
  if (maxLimit > posMax) maxLimit = posMax;
  if (minLimit > maxLimit) {
    minLimit = posMin;
    maxLimit = posMax;
  }

  _display.drawRect(x, y, w, h, _OLED_COLOR_ON);

  int innerX0 = x + 1;
  int innerX1 = x + w - 2;
  int innerW  = innerX1 - innerX0 + 1;

  int minX = map(minLimit, posMin, posMax, innerX0, innerX1);
  int maxX = map(maxLimit, posMin, posMax, innerX0, innerX1);

  // Hatch unusable left region
  for (int xx = innerX0; xx < minX; ++xx) {
    if (((xx - innerX0) & 1) == 0) {
      _display.drawLine(xx, y + 1, xx, y + h - 2, _OLED_COLOR_ON);
    }
  }

  // Hatch unusable right region
  for (int xx = maxX + 1; xx <= innerX1; ++xx) {
    if (((xx - innerX0) & 1) == 0) {
      _display.drawLine(xx, y + 1, xx, y + h - 2, _OLED_COLOR_ON);
    }
  }

  // Endpoint markers
  _display.drawLine(minX, y + 1, minX, y + h - 2, _OLED_COLOR_ON);
  _display.drawLine(maxX, y + 1, maxX, y + h - 2, _OLED_COLOR_ON);

  // Target marker: thin line
  int tgtX = map(targetPos, posMin, posMax, innerX0, innerX1);
  _display.drawLine(tgtX, y + 1, tgtX, y + h - 2, _OLED_COLOR_ON);

  // Actual marker: filled block
  if (actualPos >= 0) {
    int actX = map(actualPos, posMin, posMax, innerX0, innerX1);
    int boxW = 3;
    int boxX = actX - (boxW / 2);
    if (boxX < innerX0) boxX = innerX0;
    if (boxX > innerX1 - boxW + 1) boxX = innerX1 - boxW + 1;
    _display.fillRect(boxX, y + 2, boxW, h - 4, _OLED_COLOR_ON);
  }
}

void OledUi::drawMenu(const char* title,
                      const char* const* items,
                      int itemCount,
                      int selected,
                      bool editing,
                      const char* footerText) {
#if defined(OLED_PAN)
  (void)footerText;
  compactList(title, itemCount, selected, editing,
              [](const void* c, int i, char* o, size_t n) { snprintf(o, n, "%s", ((const char* const*)c)[i]); }, items);
  return;
#endif

  header(title);

  int start = 0;
  if (selected >= 4) start = selected - 3;

  for (int row = 0; row < 4; ++row) {
    int idx = start + row;
    if (idx >= itemCount) break;
    int y = 12 + row * 10;
    if (idx == selected) drawSelectionMarker(y, editing);
    _display.setCursor(10, y);
    _display.print(items[idx]);
  }

  footer(footerText);
  _display.display();
}

void OledUi::drawSelectServo(const uint8_t* ids,
                             int servoCount,
                             int selectedIndex) {
#if defined(OLED_PAN)
  if (servoCount <= 0) {
    compactList("Servo", 1, 0, false, [](const void*, int, char* o, size_t n) { snprintf(o, n, "none found"); }, nullptr);
    return;
  }
  compactList("Servo", servoCount, selectedIndex, false,
              [](const void* c, int i, char* o, size_t n) { snprintf(o, n, "ID %u", ((const uint8_t*)c)[i]); }, ids);
  return;
#endif

  header("Select Servo");

  if (servoCount <= 0) {
    _display.setCursor(0, 20);
    _display.print("No servos found");
    footer("Long=Back");
    _display.display();
    return;
  }

  int start = 0;
  if (selectedIndex >= 4) start = selectedIndex - 3;

  for (int row = 0; row < 4; ++row) {
    int idx = start + row;
    if (idx >= servoCount) break;
    int y = 12 + row * 10;
    if (idx == selectedIndex) drawSelectionMarker(y, false);
    _display.setCursor(10, y);
    _display.print("ID ");
    _display.print(ids[idx]);
  }

  footer("Short=Select Long=Back");
  _display.display();
}

void OledUi::drawLiveControl(uint8_t servoId,
                             int targetPos,
                             int actualPos,
                             bool torqueEnabled,
                             int minLimit,
                             int maxLimit,
                             int posMin,
                             int posMax,
                             float angleSpan,
                             int speed,
                             int acc,
                             int selected,
                             bool editing) {
#if defined(OLED_PAN)
  cLive(_real, servoId, targetPos, actualPos, torqueEnabled, minLimit, maxLimit, posMin, posMax, angleSpan, speed, acc, selected, editing);
  return;
#endif

  char right[16];
  snprintf(right, sizeof(right), "ID %u", servoId);
  headerWithRight("Live Control", right);

  // Layout (128x64, header=0-9, footer=55-63):
  //   y=11  [>] Trq:ON              180.0°   row0 (selectable), actual angle right
  //   y=22  [>] T:2047              180.0°   row1 (selectable), target angle right
  //   y=33  [>] Spd:800   [>]Acc:30          row2+3 share one line
  //   y=44  position bar (10px tall fits before footer at 55)
  //   y=55  footer

  const int yTrq = 11;
  const int yTgt = 22;
  const int ySpd = 33;
  const int yBar = 44;

  int posRange = posMax - posMin;
  if (posRange <= 0) posRange = 1; // guard against div-by-zero

  // --- Row 0: Torque toggle | actual angle (display-only) ---
  if (selected == 0) drawSelectionMarker(yTrq, editing);
  _display.setCursor(10, yTrq);
  _display.print("Trq:");
  _display.print(torqueEnabled ? "ON" : "OFF");

  if (actualPos >= 0) {
    char abuf[8];
    float adeg = angleSpan * ((float)(actualPos - posMin) / (float)posRange);
    snprintf(abuf, sizeof(abuf), "%.1f", adeg);
    // Each char is 6px wide at textSize=1; degree symbol counts as one char
    int strW = ((int)strlen(abuf) + 1) * 6;
    _display.setCursor(127 - strW, yTrq);
    _display.print(abuf);
    printDegreeSymbol();
  } else {
    _display.setCursor(110, yTrq);
    _display.print("---");
  }

  // --- Row 1: Target position | target angle ---
  if (selected == 1) drawSelectionMarker(yTgt, editing);
  _display.setCursor(10, yTgt);
  _display.print("T:");
  _display.print(targetPos);

  {
    char tbuf[8];
    float tdeg = angleSpan * ((float)(targetPos - posMin) / (float)posRange);
    snprintf(tbuf, sizeof(tbuf), "%.1f", tdeg);
    int strW = ((int)strlen(tbuf) + 1) * 6;
    _display.setCursor(127 - strW, yTgt);
    _display.print(tbuf);
    printDegreeSymbol();
  }

  // --- Row 2+3: Speed (left half) and Acceleration (right half) on one line ---
  if (selected == 2) drawSelectionMarker(ySpd, editing);
  _display.setCursor(10, ySpd);
  _display.print("Spd:");
  _display.print(speed);

  if (selected == 3) {
    _display.setCursor(66, ySpd);
    _display.print(editing ? "*" : ">");
  }
  _display.setCursor(74, ySpd);
  _display.print("Acc:");
  _display.print(acc);

  // --- Position bar ---
  drawPositionBar(targetPos, actualPos, minLimit, maxLimit, posMin, posMax, 0, yBar, 128, 9);

  footer(editing ? "Turn=chg Short=OK Long=cancel" : "Short=edit Long=back");
  _display.display();
}

void OledUi::drawServoInfo(uint8_t servoId,
                           int actualPos,
                           int voltageRaw,
                           int tempC,
                           bool online,
                           int statusByte,
                           int loadPct,
                           int currentMa,
                           int page) {
#if defined(OLED_PAN)
  cInfo(_real, servoId, actualPos, voltageRaw, tempC, online, statusByte, loadPct, currentMa, page);
  return;
#endif

  char right[16];
  snprintf(right, sizeof(right), "ID %u", servoId);

  if (page == 0) {
    // ---- Page 1: runtime values ----
    headerWithRight("Servo Info", right);

    _display.setCursor(0, 12);
    _display.print("Online: ");
    _display.print(online ? "YES" : "NO");

    _display.setCursor(0, 22);
    _display.print("Pos: ");
    if (actualPos >= 0) {
      _display.print(actualPos);
      _display.print(" ");
      printAngleFromPos(actualPos);
    } else {
      _display.print("---");
    }

    _display.setCursor(0, 32);
    _display.print("Volt: ");
    printVoltageFromRaw(voltageRaw);

    _display.setCursor(0, 42);
    _display.print("Temp: ");
    if (tempC >= 0) {
      _display.print(tempC);
      printDegreeSymbol();
      _display.print("C");
    } else {
      _display.print("---");
    }

    footer("Short=faults Long=back");

  } else {
    // ---- Page 2: faults, load, current ----
    headerWithRight("Faults", right);

    // Load and current on first row
    _display.setCursor(0, 12);
    _display.print("Load:");
    _display.print(loadPct);
    _display.print("% Cur:");
    if (currentMa >= 0) { _display.print(currentMa); _display.print("mA"); }
    else                { _display.print("---"); }

    // Fault flags
    if (statusByte < 0) {
      _display.setCursor(0, 22);
      _display.print("Status: ---");
    } else if (statusByte == 0) {
      _display.setCursor(0, 22);
      _display.print("No faults");
      _display.setCursor(0, 32);
      _display.print("All OK");
    } else {
      // Decode bits — print only active faults, up to 3 rows
      const char* faultNames[6] = {
        "Voltage", "Sensor", "Overtemp",
        "Overcurrent", "Angle", "Overload"
      };
      int row = 0;
      for (int bit = 0; bit < 6 && row < 3; ++bit) {
        if (statusByte & (1 << bit)) {
          _display.setCursor(0, 22 + row * 10);
          _display.print("! ");
          _display.print(faultNames[bit]);
          row++;
        }
      }
    }

    footer("Short=info Long=back");
  }

  _display.display();
}

void OledUi::drawConfigMenu(uint8_t servoId,
                            uint8_t stagedId,
                            int minLimit,
                            int maxLimit,
                            int torqueLimit,
                            int centerOffset,
                            int mode,
                            int baudIndex,
                            bool dirty,
                            int selected,
                            bool editing,
                            const uint32_t* baudTable,
                            int baudCount,
                            bool scsMode,
                            bool showTypeRow) {
#if defined(OLED_PAN)
  struct Ctx { uint8_t id, sid; int mn, mx, tl, off, mode, bi; bool dirty, scs; const uint32_t* bt; int bc; } cx
    { servoId, stagedId, minLimit, maxLimit, torqueLimit, centerOffset, mode, baudIndex, dirty, scsMode, baudTable, baudCount };
  compactList("Config", showTypeRow ? 8 : 7, selected, editing, [](const void* c, int i, char* o, size_t n) {
    const Ctx* x = (const Ctx*)c;
    switch (i) {
      case 0: snprintf(o, n, "NewID:%u%s", x->sid, x->dirty ? "*" : ""); break;
      case 1: snprintf(o, n, "Min:%d", x->mn); break;
      case 2: snprintf(o, n, "Max:%d", x->mx); break;
      case 3: snprintf(o, n, "TrqLim:%d", x->tl); break;
      case 4: snprintf(o, n, "Offset:%d", x->off); break;
      case 5: snprintf(o, n, "Mode:%s", x->mode == 0 ? "Servo" : "Wheel"); break;
      case 6: { int bi = (x->bi >= 0 && x->bi < x->bc) ? x->bi : 0; uint32_t b = x->bt[bi];
                if (b >= 1000000UL) snprintf(o, n, "Baud:%luM", (unsigned long)(b / 1000000UL));
                else snprintf(o, n, "Baud:%luK", (unsigned long)(b / 1000UL)); break; }
      default: snprintf(o, n, "Type:%s", x->scs ? "SCS/SC09" : "STS/3215"); break;
    }
  }, &cx);
  return;
#endif

  char right[20];
  snprintf(right, sizeof(right), "ID %u%s", servoId, dirty ? "*" : "");
  headerWithRight("Configure", right);

  // 8 items: 0=ID, 1=Min, 2=Max, 3=TrqLim, 4=Offset, 5=Mode, 6=Baud, 7=Type
  // Show 4 rows at a time, scroll with selection
  const char* labels[8] = { "NewID", "Min", "Max", "TrqLim", "Offset", "Mode", "Baud", "Type" };

  // Type row (7) shown only for ST3215/SC09 protocols
  const int itemCount = showTypeRow ? 8 : 7;
  int start = 0;
  if (selected >= 4) start = selected - 3;

  const int y0   = 12;
  const int step = 10;

  for (int row = 0; row < 4; ++row) {
    int idx = start + row;
    if (idx >= itemCount) break;
    int y = y0 + row * step;

    if (idx == selected) drawSelectionMarker(y, editing && idx != 5 && idx != 7);
    _display.setCursor(10, y);
    _display.print(labels[idx]);
    _display.print(":");

    switch (idx) {
      case 0: _display.print(stagedId);                               break;
      case 1: _display.print(minLimit);                               break;
      case 2: _display.print(maxLimit);                               break;
      case 3: _display.print(torqueLimit);                            break;
      case 4: _display.print(centerOffset);                           break;
      case 5: _display.print(mode == 0 ? "Servo" : "Wheel");         break;
      case 6: {
        int bi = (baudIndex >= 0 && baudIndex < baudCount) ? baudIndex : 0;
        uint32_t b = baudTable[bi];
        if (b >= 1000000UL)      { _display.print(b / 1000000UL); _display.print("M"); }
        else if (b >= 1000UL)    { _display.print(b / 1000UL);    _display.print("K"); }
        else                     { _display.print(b); }
        break;
      }
      case 7:
        // Type row only shown for ST3215-family protocols (scsMode param doubles
        // as showTypeRow — true=SCS, false=STS; in both cases Type row is relevant)
        _display.print(scsMode ? "SCS/SC09" : "STS/3215");
        break;
    }
  }

  footer(editing ? "Turn=chg Shrt=OK Lng=cancel" : "Shrt=edit Lng=back");
  _display.display();
}

void OledUi::drawConfirmSave(uint8_t servoId,
                             uint8_t stagedId,
                             int minLimit,
                             int maxLimit,
                             int torqueLimit,
                             int centerOffset,
                             int mode,
                             int baudIndex,
                             bool dirty,
                             int selected,
                             const uint32_t* baudTable,
                             int baudCount) {
#if defined(OLED_PAN)
  char l0[24], l1[24], l2[24];
  int bi = (baudIndex >= 0 && baudIndex < baudCount) ? baudIndex : 0; uint32_t b = baudTable[bi];
  snprintf(l0, sizeof l0, "ID:%u Mn:%d Mx:%d", stagedId, minLimit, maxLimit);
  snprintf(l1, sizeof l1, "TL:%d Ofs:%d", torqueLimit, centerOffset);
  if (b >= 1000000UL) snprintf(l2, sizeof l2, "%s %luM%s", mode == 0 ? "Servo" : "Wheel", (unsigned long)(b / 1000000UL), dirty ? " *" : "");
  else                snprintf(l2, sizeof l2, "%s %luK%s", mode == 0 ? "Servo" : "Wheel", (unsigned long)(b / 1000UL), dirty ? " *" : "");
  (void)servoId;
  cConfirm(_real, "Save?", l0, l1, l2, selected);
  return;
#endif

  char right[20];
  snprintf(right, sizeof(right), "ID %u", servoId);
  headerWithRight("Save Config?", right);

  // Compact layout — 7 values crammed into 3 rows (pairs/triples)
  _display.setCursor(0, 12);
  _display.print("ID:");  _display.print(stagedId);
  _display.print(" Mn:"); _display.print(minLimit);
  _display.print(" Mx:"); _display.print(maxLimit);

  _display.setCursor(0, 22);
  _display.print("TL:"); _display.print(torqueLimit);
  _display.print(" Ofs:"); _display.print(centerOffset);

  _display.setCursor(0, 32);
  _display.print("Md:"); _display.print(mode == 0 ? "Srv" : "Whl");
  {
    int bi = (baudIndex >= 0 && baudIndex < baudCount) ? baudIndex : 0;
    uint32_t b = baudTable[bi];
    _display.print(" Bd:");
    if (b >= 1000000UL)   { _display.print(b / 1000000UL); _display.print("M"); }
    else if (b >= 1000UL) { _display.print(b / 1000UL);    _display.print("K"); }
    else                  { _display.print(b); }
  }
  if (dirty) _display.print("*");

  // Yes / No buttons at y=44
  const int y = 44;
  if (selected == 0) {
    _display.fillRect(0, y - 1, 28, 9, _OLED_COLOR_ON);
    _display.setTextColor(_OLED_COLOR_OFF);
    _display.setCursor(4, y);  _display.print("No");
    _display.setTextColor(_OLED_COLOR_ON);
    _display.setCursor(40, y); _display.print("Yes");
  } else {
    _display.setCursor(4, y);  _display.print("No");
    _display.fillRect(36, y - 1, 32, 9, _OLED_COLOR_ON);
    _display.setTextColor(_OLED_COLOR_OFF);
    _display.setCursor(40, y); _display.print("Yes");
    _display.setTextColor(_OLED_COLOR_ON);
  }

  _display.display();
}

void OledUi::drawSaveResult(bool ok, const char* message) {
#if defined(OLED_PAN)
  compactStatus(ok ? "Save OK" : "Save fail", message, -1, nullptr, -1, "press = back");
  return;
#endif

  header(ok ? "Save OK" : "Save Failed");
  _display.setCursor(0, 16);
  _display.println(message);
  footer("Short/Long=Back");
  _display.display();
}

void OledUi::drawScanProgress(uint32_t baud,
                              int lastPingId,
                              int foundCount,
                              int totalIds) {
#if defined(OLED_PAN)
  char a[24], b[24], bd[12];
  if (baud >= 1000000UL) snprintf(bd, sizeof bd, "%luM", (unsigned long)(baud / 1000000UL)); else if (baud >= 1000UL) snprintf(bd, sizeof bd, "%luk", (unsigned long)(baud / 1000UL)); else snprintf(bd, sizeof bd, "%lu", (unsigned long)baud);
  int id = lastPingId < 0 ? 0 : lastPingId;
  snprintf(a, sizeof a, "%s  ID %d/%d", bd, id, totalIds);
  snprintf(b, sizeof b, "%d found  hold=stop", foundCount);
  compactStatus("Scan", a, totalIds ? id * 1000 / totalIds : 0, nullptr, -1, b);
  return;
#endif

  header("Scanning Bus");

  _display.setCursor(0, 14);
  _display.print("Baud: ");
  _display.println(baud);

  _display.setCursor(0, 24);
  _display.print("Poll ID: ");
  _display.println(lastPingId);

  _display.setCursor(0, 34);
  _display.print("Found: ");
  _display.println(foundCount);

  int progress = lastPingId;
  if (progress < 0) progress = 0;
  if (progress > totalIds) progress = totalIds;

  const int barX = 0;
  const int barY = 46;
  const int barW = 128;
  const int barH = 6;

  _display.drawRect(barX, barY, barW, barH, _OLED_COLOR_ON);
  int fillW = map(progress, 0, totalIds, 0, barW - 2);
  if (fillW > 0) {
    _display.fillRect(barX + 1, barY + 1, fillW, barH - 2, _OLED_COLOR_ON);
  }

  footer("Long=stop");
  _display.display();
}
// ---------------------------------------------------------------------------
// Baud-select screen: 8 named baud rates + "Scan All" at the bottom
// ---------------------------------------------------------------------------
void OledUi::drawScanBaudSelect(int selected, const uint32_t* baudTable, int baudCount) {
#if defined(OLED_PAN)
  struct Ctx { const uint32_t* t; int n; } cx{ baudTable, baudCount };
  compactList("Scan", baudCount + 1, selected, false, [](const void* c, int i, char* o, size_t n) {
    const Ctx* x = (const Ctx*)c;
    if (i >= x->n) snprintf(o, n, ">> all bauds <<");
    else if (x->t[i] >= 1000000UL) snprintf(o, n, "%lu.%03lu M", (unsigned long)(x->t[i] / 1000000UL), (unsigned long)((x->t[i] / 1000) % 1000));
    else snprintf(o, n, "%lu", (unsigned long)x->t[i]);
  }, &cx);
  return;
#endif

  header("Scan Baud Rate");

  int start = 0;
  if (selected >= 4) start = selected - 3;

  const int y0    = 12;
  const int step  = 10;
  const int total = baudCount + 1; // rates + Scan All

  for (int row = 0; row < 4; ++row) {
    int idx = start + row;
    if (idx >= total) break;
    int y = y0 + row * step;

    if (idx == selected) drawSelectionMarker(y, false);
    _display.setCursor(10, y);

    if (idx < baudCount) {
      uint32_t b = baudTable[idx];
      if (b >= 1000000UL) {
        _display.print(b / 1000000UL);
        _display.print(",000,000");
      } else {
        _display.print(b);
      }
    } else {
      _display.print(">> Scan All <<");
    }
  }

  footer("Short=scan Long=back");
  _display.display();
}

// ---------------------------------------------------------------------------
// Scan-all progress: shows which baud step we are on and ID scan progress
// ---------------------------------------------------------------------------
void OledUi::drawScanAllProgress(uint32_t currentBaud,
                                 int baudStep,
                                 int baudTotal,
                                 int lastPingId,
                                 int foundCount,
                                 int totalIds) {
#if defined(OLED_PAN)
  char a[24], b[24], bd[12];
  if (currentBaud >= 1000000UL) snprintf(bd, sizeof bd, "%luM", (unsigned long)(currentBaud / 1000000UL)); else if (currentBaud >= 1000UL) snprintf(bd, sizeof bd, "%luk", (unsigned long)(currentBaud / 1000UL)); else snprintf(bd, sizeof bd, "%lu", (unsigned long)currentBaud);
  int id = lastPingId < 0 ? 0 : lastPingId;
  snprintf(a, sizeof a, "%s %d/%d  ID %d", bd, baudStep + 1, baudTotal, id);
  snprintf(b, sizeof b, "%d found  hold=stop", foundCount);
  int per = totalIds ? id * 1000 / totalIds : 0;
  int all = baudTotal ? (baudStep * 1000 + per) / baudTotal : 0;     // overall progress across all baud rates
  compactStatus("Scan", a, per, nullptr, all, b);
  return;
#endif

  header("Scan All Bauds");

  // Baud step progress bar at top (which of the 8 baud rates)
  _display.setCursor(0, 12);
  _display.print("Baud ");
  _display.print(baudStep + 1);
  _display.print("/");
  _display.print(baudTotal);
  _display.print(": ");
  if (currentBaud >= 1000000UL) {
    _display.print(currentBaud / 1000000UL); _display.print("M");
  } else if (currentBaud >= 1000UL) {
    _display.print(currentBaud / 1000UL);    _display.print("K");
  } else {
    _display.print(currentBaud);
  }

  // Baud step bar
  {
    const int bx = 0, by = 22, bw = 128, bh = 5;
    _display.drawRect(bx, by, bw, bh, _OLED_COLOR_ON);
    int fill = map(baudStep, 0, baudTotal, 0, bw - 2);
    if (fill > 0) _display.fillRect(bx + 1, by + 1, fill, bh - 2, _OLED_COLOR_ON);
  }

  _display.setCursor(0, 30);
  _display.print("ID: ");
  _display.print(lastPingId < 0 ? 0 : lastPingId);
  _display.print("  Found: ");
  _display.print(foundCount);

  // ID scan progress bar
  {
    int progress = (lastPingId < 0) ? 0 : lastPingId;
    if (progress > totalIds) progress = totalIds;
    const int bx = 0, by = 40, bw = 128, bh = 5;
    _display.drawRect(bx, by, bw, bh, _OLED_COLOR_ON);
    int fill = map(progress, 0, totalIds, 0, bw - 2);
    if (fill > 0) _display.fillRect(bx + 1, by + 1, fill, bh - 2, _OLED_COLOR_ON);
  }

  footer("Long=stop");
  _display.display();
}

// ---------------------------------------------------------------------------
// Mode warning: shown before switching to wheel mode
// ---------------------------------------------------------------------------
void OledUi::drawModeWarn(int selected) {
#if defined(OLED_PAN)
  cConfirm(_real, "Wheel!", "Wheel mode: no limits", "hardware may break!", nullptr, selected);
  return;
#endif

  header("! Wheel Mode !");

  _display.setCursor(0, 12);
  _display.print("Wheel mode removes");
  _display.setCursor(0, 21);
  _display.print("position limits.");
  _display.setCursor(0, 30);
  _display.print("Hardware damage");
  _display.setCursor(0, 39);
  _display.print("may occur!");

  // No / Yes buttons at y=50
  const int y = 50;
  if (selected == 0) {
    _display.fillRect(0, y - 1, 28, 9, _OLED_COLOR_ON);
    _display.setTextColor(_OLED_COLOR_OFF);
    _display.setCursor(4, y);  _display.print("No");
    _display.setTextColor(_OLED_COLOR_ON);
    _display.setCursor(40, y); _display.print("Yes");
  } else {
    _display.setCursor(4, y);  _display.print("No");
    _display.fillRect(36, y - 1, 32, 9, _OLED_COLOR_ON);
    _display.setTextColor(_OLED_COLOR_OFF);
    _display.setCursor(40, y); _display.print("Yes");
    _display.setTextColor(_OLED_COLOR_ON);
  }

  _display.display();
}

// ---------------------------------------------------------------------------
// MIDI Setup screen
// Each row: [>] ID:1  CC:7  Ch:1
// Last virtual row = ">> Run / Start <<"
// If no servos: show message.
// ---------------------------------------------------------------------------
void OledUi::drawMidiSetup(const MidiServoBinding* bindings,
                            uint8_t count,
                            int selected,
                            int editStep,
                            uint8_t jumpFilter,
                            bool usbMounted) {
  // editStep: 0=navigating, 1=CC, 2=channel, 3=invert, 4=smooth, 5=jumpFilter

  const int totalBindings = (int)count + 3; // servo + Spd + Acc + Smt
  const int TOTAL_ROWS    = totalBindings + 2; // +JumpFilter +Run

  headerWithRight("MIDI Setup", usbMounted ? "USB" : "noUSB");

  if (count == 0) {
    _display.setCursor(0, 18); _display.print("No servos found.");
    _display.setCursor(0, 29); _display.print("Scan bus first.");
    footer("Long=back");
    _display.display();
    return;
  }

  int start = 0;
  if (selected >= 4) start = selected - 3;

  const int y0 = 12, step = 10;

  // Fixed pixel columns (textSize=1, 6px/char, display 128px wide):
  //  x=8  : label  3 chars right-aligned ID or Spd/Acc/Smt
  //  x=32 : C:nnn  CC number (max 3 digits = 127)
  //  x=62 : c:nn   channel  (max 2 digits = 16)
  //  x=90 : [I]    invert indicator (per-servo only)
  //  x=108: nnn    smooth value (per-servo only)

  for (int row = 0; row < 4; ++row) {
    int idx = start + row;
    if (idx >= TOTAL_ROWS) break;
    int y   = y0 + row * step;
    bool isSel = (idx == selected);

    if (idx == totalBindings) {
      // JumpFilter row — global jump threshold, 0=off
      if (isSel) drawSelectionMarker(y, editStep == 5);
      _display.setCursor(8, y);
      _display.print("JmpFlt:");
      if (isSel && editStep == 5) _display.print("[");
      if (jumpFilter == 0) _display.print("off");
      else                 _display.print(jumpFilter);
      if (isSel && editStep == 5) _display.print("]");
      continue; // do not fall through into binding rendering below

    } else if (idx == totalBindings + 1) {
      if (isSel) drawSelectionMarker(y, false);
      _display.setCursor(10, y);
      _display.print(">Run<");
      continue;
    }

    const MidiServoBinding& b = bindings[idx];
    if (isSel) drawSelectionMarker(y, editStep != 0);

    bool isGlobal = (b.servoId == MIDI_GLOBAL_SPEED ||
                     b.servoId == MIDI_GLOBAL_ACC   ||
                     b.servoId == MIDI_GLOBAL_SMOOTH);

    // --- Label (x=8) ---
    _display.setCursor(8, y);
    if      (b.servoId == MIDI_GLOBAL_SPEED)  _display.print("Spd");
    else if (b.servoId == MIDI_GLOBAL_ACC)    _display.print("Acc");
    else if (b.servoId == MIDI_GLOBAL_SMOOTH) _display.print("Smt");
    else {
      if      (b.servoId <  10) _display.print("  ");
      else if (b.servoId < 100) _display.print(" ");
      _display.print(b.servoId);
    }

    // --- CC (x=32) ---
    _display.setCursor(32, y);
    if (isSel && editStep == 1) _display.print("[");
    else                        _display.print("C:");
    if (b.cc == MIDI_CC_NONE)   _display.print("--");
    else                        _display.print(b.cc);
    if (isSel && editStep == 1) _display.print("]");

    // --- Channel (x=62) ---
    _display.setCursor(62, y);
    if (isSel && editStep == 2) _display.print("[");
    else                        _display.print("c:");
    _display.print(b.channel);
    if (isSel && editStep == 2) _display.print("]");

    // --- Invert + Smooth (per-servo only) ---
    if (!isGlobal) {
      // Invert (x=90) — [I]/[-] when editing, I/- otherwise
      _display.setCursor(90, y);
      if (isSel && editStep == 3)
        _display.print(b.inverted ? "[I]" : "[-]");
      else
        _display.print(b.inverted ? " I " : " - ");

      // Smooth (x=108) — [nn]/nn when editing, -- when zero
      _display.setCursor(108, y);
      if (isSel && editStep == 4) _display.print("[");
      if (b.smoothing == 0)       _display.print("--");
      else                        _display.print(b.smoothing);
      if (isSel && editStep == 4) _display.print("]");
    }
  }

  switch (editStep) {
    case 1: footer("Turn=CC   Shrt=next"); break;
    case 2: footer("Turn=Ch   Shrt=next"); break;
    case 3: footer("Turn=Inv  Shrt=next"); break;
    case 4: footer("Turn=Smt  Shrt=done"); break;
    case 5: footer("Turn=Jmp  Shrt=done"); break;
    default:footer("Shrt=edit Lng=back");  break;
  }

  _display.display();
}

void OledUi::drawMidiRun(const MidiServoBinding* bindings,
                          uint8_t count,
                          int selected,
                          bool usbMounted,
                          bool showMonitor,
                          MidiRunMode runMode,
                          const MidiLogEntry* log,
                          uint8_t logHead) {

  if (showMonitor) {
    headerWithRight("MIDI Monitor", usbMounted ? "USB" : "!USB");
    const int y0 = 12, step = 11;
    for (int row = 0; row < MIDI_LOG_SIZE; ++row) {
      int idx = ((int)logHead - 1 - row + MIDI_LOG_SIZE) % MIDI_LOG_SIZE;
      const MidiLogEntry& e = log[idx];
      _display.setCursor(0, y0 + row * step);
      if (!e.valid) { _display.print("---"); continue; }
      switch (e.type) {
        case MidiMsgType::CC:
          _display.print("CC"); _display.print(e.byte1);
          _display.print(" Ch:"); _display.print(e.channel);
          _display.print(" ="); _display.print(e.byte2); break;
        case MidiMsgType::NoteOn:
          _display.print("NOn N:"); _display.print(e.byte1);
          _display.print(" v:"); _display.print(e.byte2);
          _display.print(" c:"); _display.print(e.channel); break;
        case MidiMsgType::NoteOff:
          _display.print("NOff N:"); _display.print(e.byte1);
          _display.print(" c:"); _display.print(e.channel); break;
        case MidiMsgType::PitchBend:
          _display.print("PB Ch:"); _display.print(e.channel);
          _display.print(" "); _display.print(e.int14); break;
        case MidiMsgType::ProgramChange:
          _display.print("PC Ch:"); _display.print(e.channel);
          _display.print(" P:"); _display.print(e.byte1); break;
        case MidiMsgType::AfterTouch:
          _display.print("AT Ch:"); _display.print(e.channel);
          _display.print(" ="); _display.print(e.byte1); break;
        default:
          _display.print("?? Ch:"); _display.print(e.channel); break;
      }
    }
    footer("Any key=back");
    _display.display();
    return;
  }

  // ---- Servo activity list ----
  // Rows: 0..totalBindings-1 = servos+globals (bindingCount+3)
  //       totalBindings      = Mode row
  //       totalBindings+1    = Monitor row
  //       totalBindings+2    = Panic row
  const int totalBindings = (int)count + 3;  // +Spd +Acc +Smt
  const int TOTAL_ROWS    = totalBindings + 3; // +Mode +Monitor +Panic

  headerWithRight("MIDI Run", usbMounted ? "USB" : "!USB");

  int start = 0;
  if (selected >= 4) start = selected - 3;

  const int y0   = 12;
  const int step = 10;

  for (int row = 0; row < 4; ++row) {
    int idx = start + row;
    if (idx >= TOTAL_ROWS) break;
    int y = y0 + row * step;
    bool isSelected = (idx == selected);

    if (idx == totalBindings) {
      // Mode row — cycles Send+Recv / Send only / Recv only
      if (isSelected) drawSelectionMarker(y, false);
      _display.setCursor(10, y);
      _display.print("Mode:");
      _display.print(midiRunModeName(runMode));

    } else if (idx == totalBindings + 1) {
      // Monitor row
      if (isSelected) drawSelectionMarker(y, false);
      _display.setCursor(10, y);
      _display.print("MIDI Monitor");

    } else if (idx == totalBindings + 2) {
      // Panic row
      if (isSelected) {
        _display.fillRect(0, y - 1, 128, 10, _OLED_COLOR_ON);
        _display.setTextColor(_OLED_COLOR_OFF);
        _display.setCursor(10, y);
        _display.print("!! MIDI PANIC !!");
        _display.setTextColor(_OLED_COLOR_ON);
      } else {
        _display.setCursor(10, y);
        _display.print("!! MIDI PANIC !!");
      }

    } else {
      // Servo or global binding row
      const MidiServoBinding& b = bindings[idx];
      if (isSelected) drawSelectionMarker(y, false);

      _display.setCursor(10, y);
      // Label
      if (b.servoId == MIDI_GLOBAL_SPEED)       _display.print("Spd");
      else if (b.servoId == MIDI_GLOBAL_ACC)    _display.print("Acc");
      else if (b.servoId == MIDI_GLOBAL_SMOOTH) _display.print("Smt");
      else { _display.print("ID:"); _display.print(b.servoId); }

      if (b.cc == MIDI_CC_NONE) {
        _display.print(" CC:--");
      } else {
        _display.print(" C:");
        _display.print(b.cc);
        _display.print(b.rxFlash > 0 ? " \x11" : "  ");
        if (b.lastRecv >= 0) _display.print((int8_t)b.lastRecv);
        else                 _display.print("--");
        _display.print(b.txFlash > 0 ? "\x10" : " ");
        if (b.lastSent >= 0) _display.print((int8_t)b.lastSent);
        else                 _display.print("--");
      }
    }
  }

  footer("Short=select Long=setup");
  _display.display();
}

// ---------------------------------------------------------------------------
// Persist diagnostics screen
// ---------------------------------------------------------------------------
void OledUi::drawPersistDiag(const PersistDiag& d) {
  header("Flash Diag");

  const int y0   = 12;
  const int step = 8;  // 5 rows x 8px fits between header(y=10) and footer(y=54)

  // Row 0: mounted + filesystem size
  _display.setCursor(0, y0);
  _display.print("FS:");
  _display.print(d.mounted ? "OK" : "FAIL");
  if (d.mounted && d.totalBytes > 0) {
    _display.print(" ");
    _display.print(d.usedBytes / 1024);
    _display.print("/");
    _display.print(d.totalBytes / 1024);
    _display.print("K");
  }

  // Row 1: file exists + size vs expected
  _display.setCursor(0, y0 + step);
  _display.print("File:");
  if (!d.fileExists) {
    _display.print("MISSING");
  } else {
    _display.print(d.fileSize);
    _display.print("B exp:");
    _display.print(d.expectedSize);
    _display.print("B");
  }

  // Row 2: magic check
  _display.setCursor(0, y0 + step * 2);
  _display.print("Magic:");
  if (!d.fileExists) {
    _display.print("---");
  } else if (d.magic == d.expectedMagic) {
    _display.print("OK");
  } else {
    _display.print("BAD ");
    _display.print(d.magic, HEX);
  }

  // Row 3: version check
  _display.setCursor(0, y0 + step * 3);
  _display.print("Ver:");
  if (!d.fileExists) {
    _display.print("---");
  } else {
    _display.print(d.version);
    _display.print(d.version == d.expectedVersion ? " OK" : " BAD");
    _display.print(" exp:");
    _display.print(d.expectedVersion);
  }

  // Row 4: servo + MIDI counts
  _display.setCursor(0, y0 + step * 4);
  if (d.fileExists && d.magic == d.expectedMagic && d.version == d.expectedVersion) {
    _display.print("Srv:");
    _display.print(d.savedServoCount);
    _display.print(" MIDI:");
    _display.print(d.savedMidiCount);
  } else {
    _display.print("No valid data");
  }

  footer("Long=back");
  _display.display();
}

// ---------------------------------------------------------------------------
// Protocol selection screen
// ---------------------------------------------------------------------------
void OledUi::drawSelectProtocol(int activeProtocol, int cursor) {
#if defined(OLED_PAN)
  compactList("Protocol", BUS_PROTOCOL_COUNT, cursor, false,
              [](const void*, int i, char* o, size_t n) { snprintf(o, n, "%s", BUS_PROTOCOL_NAMES[i]); }, nullptr, activeProtocol);
  return;
#endif

  header("Select Protocol");

  const int y0   = 12;
  const int step = 10;

  // Scroll window: show 4 rows max, matching drawMenu()'s pattern.
  // Keeps the last visible row clear of the footer regardless of list length,
  // and headroom for future protocols beyond 5.
  int start = 0;
  if (cursor >= 4) start = cursor - 3;

  for (int row = 0; row < 4; ++row) {
    int i = start + row;
    if (i >= BUS_PROTOCOL_COUNT) break;
    int y = y0 + row * step;
    bool isCursor = (i == cursor);
    bool isActive = (i == activeProtocol);

    if (isCursor) {
      _display.fillRect(0, y - 1, 128, 10, _OLED_COLOR_ON);
      _display.setTextColor(_OLED_COLOR_OFF);
    }

    _display.setCursor(4, y);
    _display.print(isActive ? "\x10 " : "  "); // filled arrow = current
    _display.print(BUS_PROTOCOL_NAMES[i]);

    if (isCursor) _display.setTextColor(_OLED_COLOR_ON);
  }

  footer("Shrt=select  Lng=back");
  _display.display();
}

// ---------------------------------------------------------------------------
// Compact 128x32 screens (animation-station board).  Layout:
//   x 0..8     tab: white strip with the screen name as stacked letters
//   x 11..123  four 8-px text rows (selected row inverted, > = current choice in the gutter x 11..17)
//   x 125..127 scroll bar
// ---------------------------------------------------------------------------
#if defined(OLED_PAN)
static void tabLetters(const char* title, char* out) {         // initials of the words, else the first letters
  int n = 0; bool word = true;
  for (const char* p = title; *p && n < 4; ++p) {
    if (*p == ' ') { word = true; continue; }
    if (word) { out[n++] = (char)toupper((unsigned char)*p); word = false; }
  }
  if (n < 3) {                                                  // single word: first three letters
    n = 0; for (const char* p = title; *p && n < 4 && n < 4; ++p) if (*p != ' ') out[n++] = (char)toupper((unsigned char)*p);
    if (n > 4) n = 4;
  }
  out[n] = 0;
}

static void drawTab(_OLED_CLASS& g, const char* title) {
  char t[6]; tabLetters(title, t);
  g.fillRect(0, 0, 9, 32, _OLED_COLOR_ON);
  g.setTextSize(1); g.setTextColor(_OLED_COLOR_OFF);
  int n = (int)strlen(t), y0 = (32 - 8 * n) / 2;
  for (int i = 0; i < n; ++i) { g.setCursor(2, y0 + i * 8); g.write((uint8_t)t[i]); }
  g.setTextColor(_OLED_COLOR_ON);
}
#endif

void OledUi::compactList(const char* tab, int total, int selected, bool editing, ListRowFn row, const void* ctx, int activeIdx) {
#if defined(OLED_PAN)
  _OLED_CLASS& g = _real;
  g.clearDisplay(); g.setTextWrap(false);
  drawTab(g, tab);
  if (total < 1) total = 1;
  if (selected < 0) selected = 0; if (selected >= total) selected = total - 1;
  int start = selected - 1; if (start > total - 4) start = total - 4; if (start < 0) start = 0;
  char buf[24];
  for (int r = 0; r < 4; ++r) {
    int idx = start + r; if (idx >= total) break;
    int y = r * 8; bool sel = (idx == selected);
    if (sel) { if (editing) g.drawRect(11, y, 113, 8, _OLED_COLOR_ON); else g.fillRect(11, y, 113, 8, _OLED_COLOR_ON); }
    g.setTextColor(sel && !editing ? _OLED_COLOR_OFF : _OLED_COLOR_ON);
    if (idx == activeIdx) { g.setCursor(12, y); g.write((uint8_t)0x10); }
    buf[0] = 0; row(ctx, idx, buf, sizeof buf); buf[17] = 0;     // 17 chars fit between gutter and scroll bar
    g.setCursor(19, y); g.print(buf);
  }
  g.setTextColor(_OLED_COLOR_ON);
  if (total > 4) {
    g.drawFastVLine(126, 0, 32, _OLED_COLOR_ON);
    int th = 32 * 4 / total; if (th < 5) th = 5;
    int ty = (32 - th) * selected / (total - 1);
    g.fillRect(125, ty, 3, th, _OLED_COLOR_ON);
  }
  if (!holdDisplay) g.display();
#else
  (void)tab; (void)editing; (void)activeIdx;
  header("List");
  char buf[24]; int start = selected >= 4 ? selected - 3 : 0;
  for (int r = 0; r < 4 && start + r < total; ++r) { int y = 12 + r * 10; if (start + r == selected) drawSelectionMarker(y, false); _display.setCursor(10, y); buf[0] = 0; row(ctx, start + r, buf, sizeof buf); _display.print(buf); }
  _display.display();
#endif
}

void OledUi::compactStatus(const char* tab, const char* l0, int bar0, const char* l1, int bar1, const char* l2) {
#if defined(OLED_PAN)
  _OLED_CLASS& g = _real;
  g.clearDisplay(); g.setTextWrap(false);
  drawTab(g, tab);
  g.setTextSize(1); g.setTextColor(_OLED_COLOR_ON);
  g.setCursor(12, 0); if (l0) g.print(l0);
  int y = 9;
  if (bar0 >= 0) { g.drawRect(12, y, 116, 7, _OLED_COLOR_ON); int w = (114 * bar0) / 1000; if (w > 0) g.fillRect(13, y + 1, w > 114 ? 114 : w, 5, _OLED_COLOR_ON); y += 9; }
  if (l1)        { g.setCursor(12, y); g.print(l1); y += 8; }
  if (bar1 >= 0) { g.drawRect(12, y + 1, 116, 4, _OLED_COLOR_ON); int w = (114 * bar1) / 1000; if (w > 0) g.fillRect(13, y + 2, w > 114 ? 114 : w, 2, _OLED_COLOR_ON); y += 6; }
  if (l2)        { g.setCursor(12, 24); g.print(l2); }
  if (!holdDisplay) g.display();
#else
  header(tab); _display.setCursor(0, 14); if (l0) _display.println(l0); if (l1) _display.println(l1); if (l2) _display.println(l2); _display.display();
#endif
}


#if defined(OLED_PAN)
// ---- helpers for the compact screens -----------------------------------------------------------------------------
static void cField(_OLED_CLASS& g, int x, int y, const char* t, bool sel, bool editing) {
  int w = (int)strlen(t) * 6 + 2;
  if (sel && !editing) g.fillRect(x - 1, y, w, 8, _OLED_COLOR_ON);
  if (sel && editing)  g.drawRect(x - 1, y, w, 8, _OLED_COLOR_ON);
  g.setTextColor(sel && !editing ? _OLED_COLOR_OFF : _OLED_COLOR_ON);
  g.setCursor(x, y); g.print(t);
  g.setTextColor(_OLED_COLOR_ON);
}

static void cBar(_OLED_CLASS& g, int x, int y, int w, int h, int target, int actual, int minL, int maxL, int posMin, int posMax) {
  if (posMax <= posMin) posMax = posMin + 1;
  if (minL < posMin) minL = posMin;
  if (maxL > posMax) maxL = posMax;
  if (minL > maxL) { minL = posMin; maxL = posMax; }
  g.drawRect(x, y, w, h, _OLED_COLOR_ON);
  int x0 = x + 1, x1 = x + w - 2;
  auto px = [&](int v) { long r = (long)(v - posMin) * (x1 - x0) / (posMax - posMin); if (r < 0) r = 0; if (r > x1 - x0) r = x1 - x0; return x0 + (int)r; };
  int mn = px(minL), mx = px(maxL);
  for (int xx = x0; xx < mn; xx += 2)      g.drawFastVLine(xx, y + 1, h - 2, _OLED_COLOR_ON);   // unusable ranges hatched
  for (int xx = mx + 1; xx <= x1; xx += 2) g.drawFastVLine(xx, y + 1, h - 2, _OLED_COLOR_ON);
  g.drawFastVLine(mn, y + 1, h - 2, _OLED_COLOR_ON);
  g.drawFastVLine(mx, y + 1, h - 2, _OLED_COLOR_ON);
  g.drawFastVLine(px(target), y + 1, h - 2, _OLED_COLOR_ON);
  if (actual >= 0) { int ax = px(actual) - 1; if (ax < x0) ax = x0; if (ax > x1 - 2) ax = x1 - 2; g.fillRect(ax, y + 2, 3, h - 4, _OLED_COLOR_ON); }
}

static void cLive(_OLED_CLASS& g, uint8_t id, int target, int actual, bool trq, int minL, int maxL, int posMin, int posMax, float span, int speed, int acc, int sel, bool editing) {
  g.clearDisplay(); g.setTextWrap(false); g.cp437(true); g.setTextSize(1);
  drawTab(g, "LIVE");
  char b[24];
  int range = posMax - posMin; if (range <= 0) range = 1;
  snprintf(b, sizeof b, "Trq:%s", trq ? "ON" : "OFF");   cField(g, 12, 0, b, sel == 0, editing);
  snprintf(b, sizeof b, "ID%u", id);                     g.setCursor(58, 0); g.print(b);
  if (actual >= 0) snprintf(b, sizeof b, "%.1f", span * (float)(actual - posMin) / (float)range); else snprintf(b, sizeof b, "---");
  g.setCursor(127 - ((int)strlen(b) + 1) * 6, 0); g.print(b); g.write((uint8_t)248);
  snprintf(b, sizeof b, "T:%d", target);                 cField(g, 12, 8, b, sel == 1, editing);
  snprintf(b, sizeof b, "%.1f", span * (float)(target - posMin) / (float)range);
  g.setCursor(127 - ((int)strlen(b) + 1) * 6, 8); g.print(b); g.write((uint8_t)248);
  snprintf(b, sizeof b, "Spd:%d", speed);                cField(g, 12, 16, b, sel == 2, editing);
  snprintf(b, sizeof b, "Acc:%d", acc);                  cField(g, 74, 16, b, sel == 3, editing);
  cBar(g, 12, 25, 116, 7, target, actual, minL, maxL, posMin, posMax);
  g.display();
}

static void cInfo(_OLED_CLASS& g, uint8_t id, int pos, int voltRaw, int tempC, bool online, int status, int loadPct, int mA, int page) {
  g.clearDisplay(); g.setTextWrap(false); g.cp437(true); g.setTextSize(1);
  char b[28];
  if (page == 0) {
    drawTab(g, "INFO");
    snprintf(b, sizeof b, "ID %u  %s", id, online ? "online" : "OFFLINE"); g.setCursor(12, 0); g.print(b);
    if (pos >= 0) snprintf(b, sizeof b, "Pos:%d %.1f", pos, 360.0f * (float)pos / 4095.0f); else snprintf(b, sizeof b, "Pos: ---");
    g.setCursor(12, 8); g.print(b); if (pos >= 0) g.write((uint8_t)248);
    if (voltRaw >= 0) snprintf(b, sizeof b, "%.1fV", voltRaw / 10.0f); else snprintf(b, sizeof b, "---V");
    g.setCursor(12, 16); g.print(b);
    if (tempC >= 0) snprintf(b, sizeof b, "%d", tempC); else snprintf(b, sizeof b, "--");
    g.setCursor(62, 16); g.print(b); g.write((uint8_t)248); g.print("C");
    g.setCursor(12, 24); g.print("short=faults");
  } else {
    drawTab(g, "FAULT");
    if (mA >= 0) snprintf(b, sizeof b, "Load:%d%% %dmA", loadPct, mA); else snprintf(b, sizeof b, "Load:%d%% ---", loadPct);
    g.setCursor(12, 0); g.print(b);
    if (status < 0) { g.setCursor(12, 8); g.print("Status: ---"); }
    else if (status == 0) { g.setCursor(12, 8); g.print("No faults - all OK"); }
    else {
      static const char* const N[6] = { "Voltage", "Sensor", "Overtemp", "Overcurrent", "Angle", "Overload" };
      int row = 0;
      for (int bit = 0; bit < 6 && row < 3; ++bit) if (status & (1 << bit)) { g.setCursor(12, 8 + row * 8); g.print("! "); g.print(N[bit]); ++row; }
    }
  }
  g.display();
}

static void cConfirm(_OLED_CLASS& g, const char* tab, const char* l0, const char* l1, const char* l2, int sel) {
  g.clearDisplay(); g.setTextWrap(false); g.setTextSize(1);
  drawTab(g, tab);
  g.setTextColor(_OLED_COLOR_ON);
  if (l0) { g.setCursor(12, 0);  g.print(l0); }
  if (l1) { g.setCursor(12, 8);  g.print(l1); }
  if (l2) { g.setCursor(12, 16); g.print(l2); }
  cField(g, 30, 24, " No ", sel == 0, false);
  cField(g, 80, 24, " Yes ", sel != 0, false);
  g.display();
}
#endif
