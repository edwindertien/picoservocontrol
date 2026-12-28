// Wiimote over Bluetooth Classic, see wiimote.h.  Based on the picowiimote project.
// Never include TinyUSB here: its hid.h and BTstack's btstack_hid.h define the same types.
#include "wiimote.h"

WiimoteHost wiimote;

#if defined(PIO_FRAMEWORK_ARDUINO_ENABLE_BLUETOOTH)
#include <cyw43_wrappers.h>
#include "btstack.h"
#include "wii_decode.h"

namespace {
using St = WiimoteHost::St;
constexpr uint32_t WINDOW_MS = 30000;                 // one search
constexpr uint32_t START_MS = 6000, CONNECT_MS = 15000;
constexpr uint32_t SILENT_MS = 2500;                  // reports come all the time (continuous mode): none for this long = link gone.  Bluetooth itself needs up to 20 s to notice
constexpr int AXIS_STEP = 200;                        // smallest change that is passed on (of 32767)

struct Lock { Lock() { __lockBluetooth(); } ~Lock() { __unlockBluetooth(); } };   // keeps the BTstack interrupt out

// ---- shared with the BTstack callback: the main loop touches these only while it holds the Lock
volatile St   s_st = St::Idle;
HCI_STATE     s_hci = HCI_STATE_OFF;
bool          s_init = false, s_rescan = false;
uint32_t      s_until = 0, s_since = 0;               // end of the search window / start of the present state
uint16_t      s_cid = 0;
bd_addr_t     s_addr;
uint8_t       s_desc[512];                            // HID descriptor of the Wiimote: 217 bytes
btstack_packet_callback_registration_t s_reg;
const char*   s_last = "";                            // why the last attempt ended, for the menu

// configuration steps after connecting.  One step at a time, sent from poll(): the callback must never wait.
enum class Job : uint8_t { None, Leds, Mode, Status, ExtInit, ExtNoCrypt, ExtRead };
Job           s_job = Job::None, s_after = Job::None; // s_after: what follows Mode
uint32_t      s_due = 0;
uint8_t       s_tries = 0, s_errs = 0;               // no answer / answered 'not ready' while asking for the extension
bool          s_extBad = false;                       // something is plugged in that we do not know: do not ask again
volatile bool s_nunchuk = false;
volatile int  s_batt = -1;
uint8_t       s_tx[22];                               // BTstack keeps the pointer until the report is on the air

Wii::Raw      s_raw;
uint16_t      s_pressed = 0;                          // buttons that went down since the last poll (a short press is never lost)
bool          s_new = false;
uint32_t      s_rx = 0;                               // last sign of life

// messages from the callback; printed by poll()
struct Log { const char* t; uint32_t v; };
Log           s_log[8]; uint8_t s_logN = 0;
void note(const char* t, uint32_t v = 0) { if (s_logN < 8) s_log[s_logN++] = {t, v}; }

void setState(St s) { s_st = s; s_since = millis(); }
void next(Job j, uint32_t ms) { if (j != s_job) s_tries = 0; s_job = j; s_due = millis() + ms; }

// Pairing keys stay in RAM (one device).  The default store writes them to flash, and a flash write stops core 1 = the USB host.
bool s_keyOk = false; bd_addr_t s_keyAddr; link_key_t s_key; link_key_type_t s_keyType;
void kNop() {}
void kAddr(bd_addr_t) {}
int  kGet(bd_addr_t a, link_key_t k, link_key_type_t* t) { if (!s_keyOk || memcmp(a, s_keyAddr, 6)) return 0; memcpy(k, s_key, sizeof(link_key_t)); *t = s_keyType; return 1; }
void kPut(bd_addr_t a, link_key_t k, link_key_type_t t) { memcpy(s_keyAddr, a, 6); memcpy(s_key, k, sizeof(link_key_t)); s_keyType = t; s_keyOk = true; }
void kDel(bd_addr_t a) { if (!memcmp(a, s_keyAddr, 6)) s_keyOk = false; }
int  kItInit(btstack_link_key_iterator_t*) { return 0; }
int  kItNext(btstack_link_key_iterator_t*, bd_addr_t, link_key_t, link_key_type_t*) { return 0; }
void kItDone(btstack_link_key_iterator_t*) {}
const btstack_link_key_db_t KEYS = {kNop, kAddr, kNop, kGet, kPut, kDel, kItInit, kItNext, kItDone};

void linkReset() {
  s_cid = 0; s_job = s_after = Job::None; s_nunchuk = false; s_extBad = false; s_errs = 0; s_batt = -1; s_new = false; s_pressed = 0; s_raw = Wii::Raw();
}

void scan() { s_rescan = false; if (gap_inquiry_start(8) == ERROR_CODE_SUCCESS) setState(St::Scanning); else { setState(St::Scanning); s_rescan = true; } }   // 8 x 1.28 s

void tryAgain() {                                     // after a failed connection: go on searching until the window ends (poll() checks it)
  linkReset(); s_keyOk = false;
  if (s_hci == HCI_STATE_WORKING) { setState(St::Scanning); s_rescan = true; } else setState(St::Idle);
}

void onReport(const uint8_t* r, uint16_t len) {
  if (len < 4 || r[0] != 0xA1) return;
  s_rx = millis();
  switch (r[1]) {
    case 0x20: {                                      // status: asked for, or something was plugged in / pulled out.  The Wiimote then waits for a new report mode
      if (len < 5) return;
      if (len >= 8) s_batt = r[7] >= 200 ? 100 : r[7] / 2;
      bool ext = r[4] & 0x02;
      if (!ext) { if (s_nunchuk) note("Nunchuk pulled out"); s_nunchuk = false; s_extBad = false; s_errs = 0; }
      if (s_job == Job::Leds) return;                 // still starting: the status is asked for right after
      bool detecting = s_job == Job::ExtInit || s_job == Job::ExtNoCrypt || s_job == Job::ExtRead;
      if (ext && detecting) return;                   // ends with Mode by itself
      s_after = ext && !s_nunchuk && !s_extBad ? Job::ExtInit : Job::None;
      next(Job::Mode, 10);
      return; }
    case 0x22: {                                      // answer to a register write
      if (len < 6 || r[4] != 0x16) return;
      if (r[5]) {                                     // not ready yet: start again, a few times
        if (s_job != Job::ExtInit && s_job != Job::ExtNoCrypt) return;
        if (++s_errs < 8) next(Job::ExtInit, 500);
        else { s_extBad = true; note("extension refuses, ignored; error", r[5]); s_after = Job::None; next(Job::Mode, 10); }
      } else if (s_job == Job::ExtInit) next(Job::ExtNoCrypt, 10);
      else if (s_job == Job::ExtNoCrypt) next(Job::ExtRead, 10);
      return; }
    case 0x21: {                                      // register contents: the extension's id
      if (s_job != Job::ExtRead || len < 13) return;
      if (!(r[4] & 0x0F) && Wii::isNunchuk(&r[7])) { s_nunchuk = true; note("Nunchuk found"); }
      else { s_extBad = true; note("unknown extension, ignored: id byte", r[11]); }
      s_after = Job::None; next(Job::Mode, 10);
      return; }
    default: {
      Wii::Raw n;
      if (!Wii::parse(r, len, n)) return;
      s_pressed |= (uint16_t)(n.btn & ~s_raw.btn); s_raw = n; s_new = true; }
  }
}

void onPacket(uint8_t type, uint16_t, uint8_t* p, uint16_t) {
  if (type != HCI_EVENT_PACKET) return;
  switch (hci_event_packet_get_type(p)) {
    case BTSTACK_EVENT_STATE:
      s_hci = (HCI_STATE)btstack_event_state_get_state(p);
      if (s_hci == HCI_STATE_WORKING) { gap_discoverable_control(0); gap_connectable_control(0); if (s_st == St::Starting) scan(); }
      else if (s_hci == HCI_STATE_OFF && s_st != St::Starting) { linkReset(); setState(St::Idle); }
      break;
    case GAP_EVENT_INQUIRY_RESULT: {
      if (s_st != St::Scanning) break;
      uint32_t cod = gap_event_inquiry_result_get_class_of_device(p);
      if (cod != 0x002504 && cod != 0x000508) break;  // Wiimote / Wiimote Plus.  Not "any input device": that would also take a Bluetooth mouse in the room
      gap_event_inquiry_result_get_bd_addr(p, s_addr);
      note("found, connecting; device class", cod);
      gap_inquiry_stop();
      setState(St::Connecting);
      { uint8_t e = hid_host_connect(s_addr, HID_PROTOCOL_MODE_REPORT, &s_cid); if (e) { note("connect refused, error", e); tryAgain(); } }
      break; }
    case GAP_EVENT_INQUIRY_COMPLETE:
      if (s_st == St::Scanning) s_rescan = true;
      break;
    case HCI_EVENT_PIN_CODE_REQUEST: {                // 1 + 2 mode: the PIN is the Wiimote's own address, backwards
      bd_addr_t a; hci_event_pin_code_request_get_bd_addr(p, a);
      uint8_t pin[6]; for (int i = 0; i < 6; ++i) pin[i] = a[5 - i];
      gap_pin_code_response_binary(a, pin, 6);
      break; }
    case HCI_EVENT_HID_META:
      switch (hci_event_hid_meta_get_subevent_code(p)) {
        case HID_SUBEVENT_INCOMING_CONNECTION: hid_host_decline_connection(hid_subevent_incoming_connection_get_hid_cid(p)); break;
        case HID_SUBEVENT_CONNECTION_OPENED: {
          uint8_t e = hid_subevent_connection_opened_get_status(p);
          if (s_st != St::Connecting) { if (!e) hid_host_disconnect(hid_subevent_connection_opened_get_hid_cid(p)); break; }   // stopped meanwhile
          if (e) { note(e == 0x0B ? "refused: paired with something else, hold SYNC on it for 15 s; error" : e == 0x04 ? "does not answer (1 + 2 released?); error" : "connection failed, error", e); tryAgain(); break; }
          linkReset(); s_cid = hid_subevent_connection_opened_get_hid_cid(p); s_rx = millis(); setState(St::Connected);
          next(Job::Leds, 600);                       // normally the descriptor event moves this forward
          break; }
        case HID_SUBEVENT_DESCRIPTOR_AVAILABLE:
          if (s_st == St::Connected && s_job == Job::Leds) next(Job::Leds, 80);
          break;
        case HID_SUBEVENT_REPORT:
          if (s_st == St::Connected) onReport(hid_subevent_report_get_report(p), hid_subevent_report_get_report_len(p));
          break;
        case HID_SUBEVENT_CONNECTION_CLOSED:
          if (s_st == St::Connected) { linkReset(); setState(St::Idle); s_last = "lost"; }
          else if (s_st == St::Connecting) tryAgain();
          break;
        default: break;
      }
      break;
    default: break;
  }
}

bool send(uint8_t id, uint8_t len) { return hid_host_send_report(s_cid, id, s_tx, len) == ERROR_CODE_SUCCESS; }

void runJob() {                                       // with the Lock held
  if (s_st != St::Connected || s_job == Job::None || (int32_t)(millis() - s_due) < 0) return;
  memset(s_tx, 0, sizeof s_tx);
  auto reg = [](uint32_t a) { s_tx[0] = 0x04; s_tx[1] = (uint8_t)(a >> 16); s_tx[2] = (uint8_t)(a >> 8); s_tx[3] = (uint8_t)a; };
  switch (s_job) {
    case Job::Leds: s_tx[0] = 0x10; if (send(0x11, 1)) { s_after = Job::Status; next(Job::Mode, 60); } else s_due = millis() + 20; break;
    case Job::Mode:                                   // 04 = keep sending, also without changes
      s_tx[0] = 0x04; s_tx[1] = s_nunchuk ? 0x35 : 0x31;
      if (send(0x12, 2)) { Job a = s_after; s_after = Job::None; next(a, a == Job::ExtInit ? 300 : 60); } else s_due = millis() + 20;
      break;
    default:                                          // steps with an answer: repeat after a second without one
      if (++s_tries > 6) {
        if (s_job != Job::Status) { note("extension does not answer, ignored"); s_extBad = true; }
        s_after = Job::None; next(Job::Mode, 10); break;
      }
      s_due = millis() + 1000;
      if (s_job == Job::Status) send(0x15, 1);
      else if (s_job == Job::ExtInit) { reg(0xA400F0); s_tx[4] = 1; s_tx[5] = 0x55; send(0x16, 21); }
      else if (s_job == Job::ExtNoCrypt) { reg(0xA400FB); s_tx[4] = 1; s_tx[5] = 0x00; send(0x16, 21); }
      else { reg(0xA400FA); s_tx[5] = 6; send(0x17, 6); }
  }
}

// BTstack runs in an interrupt on core 0's 4 kB stack, on top of whatever the main loop is doing.  The unused part is filled with a
// pattern when Bluetooth is first started; 'wii' then shows how much was never touched.  Directly below it is the stack of core 1.
extern "C" uint32_t __StackOneTop, __StackTop;
constexpr uint32_t PAINT = 0xC5C5A5A5;
bool s_painted = false;
void __attribute__((noinline)) paintStack() {
  uint32_t irq = save_and_disable_interrupts();
  uint32_t here; uint32_t* end = &here - 32;            // stay clear of this function's own frame
  for (volatile uint32_t* p = &__StackOneTop; p < end; ++p) *p = PAINT;
  restore_interrupts(irq);
  s_painted = true;
}
int stackFree() { const uint32_t* p = &__StackOneTop; while (p < &__StackTop && *p == PAINT) ++p; return (int)((const uint8_t*)p - (const uint8_t*)&__StackOneTop); }

// ---- main loop only
Wii::Decoder  m_dec;
int16_t       m_sent[Wii::AXES];
uint8_t       m_mask = 0;
uint16_t      m_btn = 0;
bool          m_first = true;                         // no data yet since the connection
} // namespace

St   WiimoteHost::state() const { return s_st; }
bool WiimoteHost::nunchuk() const { return s_nunchuk; }
int  WiimoteHost::battery() const { return s_batt; }

bool WiimoteHost::connect() {
  Lock l;
  if (s_st != St::Idle) return false;
  s_last = ""; linkReset(); s_until = millis() + WINDOW_MS;
  if (!s_init) {
    s_init = true; paintStack();
    l2cap_init();
    hci_set_link_key_db(&KEYS);
    hid_host_init(s_desc, sizeof s_desc);
    hid_host_register_packet_handler(&onPacket);
    gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_SNIFF_MODE | LM_LINK_POLICY_ENABLE_ROLE_SWITCH);
    hci_set_master_slave_policy(HCI_ROLE_MASTER);
    s_reg.callback = &onPacket;
    hci_add_event_handler(&s_reg);
  }
  if (s_hci == HCI_STATE_WORKING) { scan(); return true; }
  setState(St::Starting);
  if (hci_power_control(HCI_POWER_ON)) { s_last = "radio error"; setState(St::Idle); return false; }
  return true;
}

void WiimoteHost::stop() {
  Lock l;
  St s = s_st;
  if (s == St::Scanning) gap_inquiry_stop();
  if ((s == St::Connecting || s == St::Connected) && s_cid) hid_host_disconnect(s_cid);
  linkReset(); setState(St::Idle); s_last = "";
}

void WiimoteHost::radioDown() {
  if (s_hci == HCI_STATE_OFF && s_st != St::Starting) return;
  if (s_st != St::Idle) Serial.println(F("[wii] disconnected: the radio is switched off together with Wi-Fi"));
  stop();
  { Lock l; hci_power_control(HCI_POWER_OFF); }
  for (uint32_t t = millis(); millis() - t < 1000; delay(5)) { Lock l; if (s_hci == HCI_STATE_OFF) return; }
  Serial.println(F("[wii] Bluetooth did not stop in time"));
}

int WiimoteHost::poll(HostInputEvent* out, int max) {
  if (!s_init || max < MAX_EV) return 0;
  uint32_t now = millis();
  Log lg[8]; uint8_t nl; Wii::Raw raw; uint16_t pressed; bool fresh, on;
  {
    Lock l;
    if (s_st == St::Starting && now - s_since > START_MS) { note("Bluetooth does not start"); s_last = "radio error"; hci_power_control(HCI_POWER_OFF); setState(St::Idle); }
    if (s_st == St::Connecting && now - s_since > CONNECT_MS) { note("connection takes too long"); if (s_cid) hid_host_disconnect(s_cid); tryAgain(); }
    if (s_st == St::Scanning) {
      if ((int32_t)(now - s_until) >= 0) { gap_inquiry_stop(); note("no Wiimote found"); s_last = "not found"; setState(St::Idle); }
      else if (s_rescan) scan();
    }
    if (s_st == St::Connected && now - s_rx > SILENT_MS && (int32_t)(now - s_rx) > 0) { note("no data any more, disconnected"); if (s_cid) hid_host_disconnect(s_cid); linkReset(); s_last = "lost"; setState(St::Idle); }
    runJob();
    nl = s_logN; memcpy(lg, s_log, sizeof lg); s_logN = 0;
    raw = s_raw; pressed = s_pressed; fresh = s_new; s_new = false; s_pressed = 0;
    on = s_st == St::Connected;
  }
  for (int i = 0; i < nl; ++i) { if (lg[i].v) Serial.printf("[wii] %s 0x%02lX\n", lg[i].t, (unsigned long)lg[i].v); else Serial.printf("[wii] %s\n", lg[i].t); }

  int n = 0;
  auto ev = [&](HostEvtType t, uint8_t idx, int v) { HostInputEvent e; e.type = t; e.devIndex = SLOT; e.index = idx; e.value = (int16_t)v; e.tUs = 0; if (n < max) out[n++] = e; };
  if (!on) {
    if (_online) { _online = false; Serial.println(F("[wii] disconnected")); ev(HostEvtType::Disconnected, 0, 0); }
    m_first = true;
    return n;
  }
  if (!fresh) return n;
  if (m_first) {                                      // the device exists for the station from its first data on
    m_first = false; m_dec.reset(); m_mask = 0; _online = true;
    uint16_t old = m_btn; m_btn = raw.btn; pressed = 0;                         // 1 and 2 are still held from connecting: not a press
    Serial.println(F("[wii] connected")); ev(HostEvtType::Connected, 0, 0);
    for (int b = 0; b < 15; ++b) if (old & ~raw.btn & (1u << b)) ev(HostEvtType::HidButton, (uint8_t)b, 0);   // was held when the link broke
  }
  m_dec.step(raw, s_nunchuk);
  for (int a = 0; a < Wii::AXES; ++a) {
    if (a != 2 && a != 3 && !s_nunchuk && !(m_mask & (1u << a))) continue;      // never had a Nunchuk: no stick axes
    int v = m_dec.axis[a], d = v - m_sent[a];
    if ((m_mask & (1u << a)) && (d == 0 || (d > -AXIS_STEP && d < AXIS_STEP && v != 0 && v != 32767 && v != -32767))) continue;
    m_sent[a] = (int16_t)v; m_mask |= (uint8_t)(1u << a); ev(HostEvtType::HidAxis, (uint8_t)a, v);
  }
  for (int b = 0; b < 15; ++b) {
    uint16_t bit = (uint16_t)(1u << b); bool was = m_btn & bit, is = m_dec.btn & bit, hit = pressed & bit;
    if (hit && was && is) ev(HostEvtType::HidButton, (uint8_t)b, 0);            // released and pressed again between two polls
    if ((is && !was) || hit) ev(HostEvtType::HidButton, (uint8_t)b, 1);
    if (!is && (was || hit)) ev(HostEvtType::HidButton, (uint8_t)b, 0);
  }
  m_btn = m_dec.btn;
  return n;
}

void WiimoteHost::text(char* b, size_t n) const {
  switch (state()) {
    case St::Starting:   snprintf(b, n, "Wiimote: starting"); break;
    case St::Scanning:   snprintf(b, n, "Hold 1+2 on Wiimote"); break;
    case St::Connecting: snprintf(b, n, "Wiimote: found..."); break;
    case St::Connected:  if (s_batt >= 0) snprintf(b, n, "Wiimote%s on %d%%", s_nunchuk ? "+Nun" : "", (int)s_batt); else snprintf(b, n, "Wiimote on"); break;
    default:             snprintf(b, n, "Wiimote: %s", s_last[0] ? s_last : "connect"); break;
  }
}

void WiimoteHost::print() const {
  static const char* const NAME[] = {"off", "starting Bluetooth", "searching: hold 1 + 2 on the Wiimote", "connecting", "connected"};
  Serial.printf("Wiimote: %s%s%s\n", NAME[(int)state()], state() == St::Idle && s_last[0] ? ", last time: " : "", state() == St::Idle ? s_last : "");
  if (s_painted) Serial.printf("  core 0 stack: %d of 4096 bytes never used since Bluetooth started;  free heap: %d bytes\n", stackFree(), rp2040.getFreeHeap());
  if (state() != St::Connected) return;
  Serial.printf("  %s   Nunchuk: %s   battery: %d %%\n", bd_addr_to_str(s_addr), s_nunchuk ? "yes" : "no", (int)s_batt);
  Serial.printf("  stick %d %d   tilt: roll %d pitch %d   Nunchuk tilt %d %d   buttons %04X   raw accel %d %d %d\n", m_dec.axis[0], m_dec.axis[1], m_dec.axis[2], m_dec.axis[3], m_dec.axis[4], m_dec.axis[5], m_dec.btn, s_raw.a[0], s_raw.a[1], s_raw.a[2]);
}

#else  // ------------------------------------------------ no Bluetooth in this build
WiimoteHost::St WiimoteHost::state() const { return St::Idle; }
bool WiimoteHost::nunchuk() const { return false; }
int  WiimoteHost::battery() const { return -1; }
bool WiimoteHost::connect() { return false; }
void WiimoteHost::stop() {}
void WiimoteHost::radioDown() {}
int  WiimoteHost::poll(HostInputEvent*, int) { return 0; }
void WiimoteHost::text(char* b, size_t n) const { snprintf(b, n, "Wiimote: not built in"); }
void WiimoteHost::print() const { Serial.println(F("Wiimote support is not in this build (use anim_pico2w_host)")); }
#endif
