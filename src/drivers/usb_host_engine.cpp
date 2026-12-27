#include "usb_host_engine.h"
#include <string.h>
#if __has_include(<hardware/sync.h>)
#include <hardware/sync.h>      // __dmb()
#endif

#if defined(ANIM_USB_HOST)
// Include order matters (see the usb2midi project): SDK pio header first, then pio_usb, then TinyUSB.
#include "hardware/pio.h"
#include "pio_usb.h"
#include <Adafruit_TinyUSB.h>
#include "../anim/hid/device_registry.h"
#endif

UsbHostEngine usbHost;

// ---------------------------------------------------------------------------
// Core 0 API
// ---------------------------------------------------------------------------
void UsbHostEngine::begin(uint8_t, uint8_t) {
  // Intentionally empty.  Core 1 starts the host stack (and may already have enumerated a device and queued events)
  // before core 0 reaches this call; the object is zero-initialised, so there is nothing to reset here.
}

int UsbHostEngine::drainEvents(HostInputEvent* out, int maxEvents) {
  int n = 0;
  while (n < maxEvents) {
    uint32_t h = _head, t = _tail;
    if (h == t) break;
    __dmb();
    uint32_t idx = t % HOST_EVT_RING_SIZE;
    out[n].type     = (HostEvtType)_ring[idx].type;
    out[n].devIndex = (uint8_t)_ring[idx].devIndex;
    out[n].channel  = (uint8_t)_ring[idx].channel;
    out[n].index    = (uint8_t)_ring[idx].index;
    out[n].value    = (int16_t)_ring[idx].value;
    out[n].status   = (uint8_t)_ring[idx].status;
    __dmb();
    _tail = t + 1;
    ++n;
  }
  return n;
}

const char* UsbHostEngine::deviceName(int slot) const {
  if (slot < 0 || slot >= 4 || _devName[slot][0] == '\0') return "---";
  return _devName[slot];
}

bool UsbHostEngine::sendMidi(const uint8_t* msg, uint8_t len) {
  if (!_midiMounted || len == 0 || len > 3) return false;
  uint32_t h = _txHead, next = h + 1;
  if ((next % HOST_TX_RING_SIZE) == (_txTail % HOST_TX_RING_SIZE)) return false;
  uint32_t i = h % HOST_TX_RING_SIZE;
  for (uint8_t k = 0; k < len; ++k) _tx[i].b[k] = msg[k];
  _tx[i].n = len;
  __dmb();
  _txHead = next;
  return true;
}

// ---------------------------------------------------------------------------
// Core 1 API
// ---------------------------------------------------------------------------
void UsbHostEngine::pushEvent(const HostInputEvent& evt) {
  uint32_t h = _head, next = h + 1;
  if ((next % HOST_EVT_RING_SIZE) == (_tail % HOST_EVT_RING_SIZE)) return;     // full: drop
  uint32_t idx = h % HOST_EVT_RING_SIZE;
  _ring[idx].type = evt.type; _ring[idx].devIndex = evt.devIndex; _ring[idx].channel = evt.channel;
  _ring[idx].index = evt.index; _ring[idx].value = evt.value; _ring[idx].status = evt.status; _ring[idx].tUs = evt.tUs;
  __dmb();
  _head = next;
}

bool UsbHostEngine::popTx(uint8_t* msg, uint8_t& len) {
  uint32_t t = _txTail;
  if (t == _txHead) return false;
  __dmb();
  uint32_t i = t % HOST_TX_RING_SIZE;
  len = _tx[i].n;
  for (uint8_t k = 0; k < len; ++k) msg[k] = _tx[i].b[k];
  __dmb();
  _txTail = t + 1;
  return true;
}

void UsbHostEngine::notifyConnected(uint8_t devAddr, uint16_t vid, uint16_t pid) {
  const char* name = "USB Dev";
  for (const auto& d : KNOWN_DEVICES) if (d.vid == vid && d.pid == pid) { name = d.name; break; }
  int slot = (devAddr > 0) ? (devAddr - 1) & 3 : 0;
  strncpy(_devName[slot], name, 11); _devName[slot][11] = '\0';
  _vid[slot] = vid; _pid[slot] = pid;
  _connectedCount++;
  HostInputEvent e; e.type = HostEvtType::Connected; e.devIndex = (uint8_t)slot; e.value = 0;
  pushEvent(e);
}

void UsbHostEngine::notifyDisconnected(uint8_t devAddr) {
  int slot = (devAddr > 0) ? (devAddr - 1) & 3 : 0;
  _devName[slot][0] = '\0'; _vid[slot] = _pid[slot] = 0;
  if (_connectedCount > 0) _connectedCount--;
  HostInputEvent e; e.type = HostEvtType::Disconnected; e.devIndex = (uint8_t)slot;
  pushEvent(e);
}

// ---------------------------------------------------------------------------
// TinyUSB host (core 1) — only when ANIM_USB_HOST
// ---------------------------------------------------------------------------
#if defined(ANIM_USB_HOST)

static Adafruit_USBH_Host USBHost;

// HID devices: one parser state per device address (max 4)
namespace {
struct HidSlot { bool used = false; uint8_t addr = 0; DeviceType type = DEV_GENERIC; HIDDeviceState st;
                 int16_t sent[MAX_AXES] = {}; uint8_t sentMask = 0; };   // last axis values passed on to core 0
// Most HID devices repeat every axis in every report (BetaFPV: ~100 reports/s), so only real changes become events.
// A small dead-band hides sensor noise; the exact rest value (0) and the ends are always passed on, so a released
// SpaceMouse cap or a stick at its stop never stays a few counts off.
constexpr int AXIS_DEADBAND = 64;                         // of +-32767 (BetaFPV: 2 raw counts of 0..2047)
bool axisWorthSending(HidSlot& s, uint8_t a, int16_t v) {
  if (!(s.sentMask & (1u << a))) return true;
  int d = (int)v - (int)s.sent[a];
  if (d == 0) return false;
  return d >= AXIS_DEADBAND || d <= -AXIS_DEADBAND || v == 0 || v >= 32000 || v <= -32000;
}
HidSlot hidSlots[4];
HidSlot* hidFind(uint8_t addr) { for (auto& s : hidSlots) if (s.used && s.addr == addr) return &s; return nullptr; }
HidSlot* hidAlloc(uint8_t addr) { HidSlot* f = hidFind(addr); if (f) return f; for (auto& s : hidSlots) if (!s.used) { s = HidSlot(); s.used = true; s.addr = addr; return &s; } return nullptr; }
uint8_t slotOf(uint8_t addr) { return addr > 0 ? (addr - 1) & 3 : 0; }
}

void usbHostSetup1(uint8_t dpPin) {
  static pio_usb_configuration_t cfg = PIO_USB_DEFAULT_CONFIG;
  cfg.pin_dp = dpPin;
  usbHost.stage = 3;
  USBHost.configure_pio_usb(1, &cfg);
  usbHost.stage = 4;
  USBHost.begin(1);
  usbHost.stage = 5;
  usbHost.setReady();
}

void usbHostLoop1() {
  USBHost.task();
  // MIDI output queued by core 0.  Whole 4-byte USB-MIDI packets only: tuh_midi_stream_write() stops half-way through a message
  // when its 64-byte buffer (16 messages) is full, and then glues the next message onto the half one = random CCs / notes at the panel.
  static uint8_t pk[4]; static bool pending = false;      // packet that did not fit yet: sent first on a later pass
  uint8_t m[3] = {0, 0, 0}, n;
  bool any = false;
  if (!usbHost.midiMounted()) pending = false;
  while (usbHost.midiMounted()) {
    if (!pending) {
      m[1] = m[2] = 0;
      if (!usbHost.popTx(m, n)) break;
      ++usbHost.txPopped;
      if (m[0] < 0x80 || m[0] >= 0xF0) { ++usbHost.txShort; continue; }      // channel messages only
      pk[0] = m[0] >> 4; pk[1] = m[0]; pk[2] = m[1]; pk[3] = m[2];           // cable 0, code index = message type
      pending = true;
    }
    if (!tuh_midi_mounted(0)) { ++usbHost.txNoDev; pending = false; continue; }
    if (!tuh_midi_packet_write(0, pk)) { ++usbHost.txWait; break; }          // buffer full: the rest stays queued
    ++usbHost.txWritten; pending = false; any = true;
  }
  if (any) tuh_midi_write_flush(0);
}

extern "C" {

void tuh_mount_cb(uint8_t dev_addr) {
  uint16_t vid = 0, pid = 0;
  tuh_vid_pid_get(dev_addr, &vid, &pid);
  usbHost.notifyConnected(dev_addr, vid, pid);
}
void tuh_umount_cb(uint8_t dev_addr) {
  HidSlot* s = hidFind(dev_addr); if (s) s->used = false;
  usbHost.notifyDisconnected(dev_addr);
}

// ---- HID: parse with the mapper's report parsers, emit changed axes / buttons ----
void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance, uint8_t const*, uint16_t) {
  uint16_t vid = 0, pid = 0; tuh_vid_pid_get(dev_addr, &vid, &pid);
  HidSlot* s = hidAlloc(dev_addr);
  if (s) s->type = classify_device(vid, pid);
  tuh_hid_receive_report(dev_addr, instance);
}
void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t) { HidSlot* s = hidFind(dev_addr); if (s) s->used = false; }

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance, uint8_t const* report, uint16_t len) {
  HidSlot* s = hidFind(dev_addr);
  if (s) {
    memset(s->st.axis_changed, 0, MAX_AXES);
    s->st.buttons_changed = 0;
    if (parse_report(s->type, s->st, report, len)) {
      uint8_t slot = slotOf(dev_addr);
      for (uint8_t a = 0; a < s->st.axis_count && a < MAX_AXES; ++a) {
        if (!s->st.axis_changed[a] || !axisWorthSending(*s, a, s->st.axis[a])) continue;
        s->sent[a] = s->st.axis[a]; s->sentMask |= (uint8_t)(1u << a);
        HostInputEvent e; e.type = HostEvtType::HidAxis; e.devIndex = slot; e.index = a; e.value = s->st.axis[a];
        usbHost.pushEvent(e);
      }
      for (uint8_t b = 0; b < 32 && s->st.buttons_changed; ++b) {
        if (!(s->st.buttons_changed & (1u << b))) continue;
        HostInputEvent e; e.type = HostEvtType::HidButton; e.devIndex = slot; e.index = b; e.value = (s->st.buttons >> b) & 1;
        usbHost.pushEvent(e);
      }
    }
  }
  tuh_hid_receive_report(dev_addr, instance);
}

// ---- USB-MIDI host (TinyUSB >= 0.19 API, single device) ----
void tuh_midi_mount_cb(uint8_t idx, const tuh_midi_mount_cb_t*) { (void)idx; usbHost.setMidiMounted(true); }
void tuh_midi_umount_cb(uint8_t) { usbHost.setMidiMounted(false); }

void tuh_midi_rx_cb(uint8_t idx, uint32_t) {
  uint8_t pk[4];
  while (tuh_midi_packet_read(idx, pk)) {
    uint8_t cin = pk[0] & 0x0F;
    if (cin < 0x8 || cin > 0xE) continue;                // channel voice messages only
    uint8_t st = pk[1], ty = st & 0xF0;
    HostInputEvent e; e.devIndex = 0; e.channel = (st & 0x0F) + 1; e.status = st; e.index = pk[2]; e.value = pk[3]; e.tUs = micros();
    if (ty == 0xB0)                      e.type = HostEvtType::MidiCC;
    else if (ty == 0x90 && pk[3] > 0)    e.type = HostEvtType::MidiNoteOn;
    else if (ty == 0x80 || ty == 0x90)  { e.type = HostEvtType::MidiNoteOff; e.value = 0; }
    else                                 e.type = HostEvtType::MidiOther;
    usbHost.pushEvent(e);
  }
}
void tuh_midi_tx_cb(uint8_t, uint32_t) {}

} // extern "C"

#else  // ------------------------------------------------ no host build: empty shell
void usbHostSetup1(uint8_t) {}
void usbHostLoop1() {}
#endif