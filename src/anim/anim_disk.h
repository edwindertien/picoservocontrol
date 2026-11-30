#pragma once
// ---------------------------------------------------------------------------
// USB disk mode: the SD card appears as a drive on the PC (USB mass storage next to the MIDI + serial interfaces).
//   init()  once at start-up, BEFORE the USB device enumerates: adds the MSC interface, with "no media" for now
//   enter() the firmware lets go of the SD card (the caller must have unmounted its own file system first),
//           opens the raw card and tells the PC that a disk is present
// Leaving the mode = reboot (the firmware's file-system cache is stale after the PC wrote to the card).
// Not MTP: the Pico side has no MTP stack; MSC works on every OS (eject the drive on the PC before rebooting).
// ---------------------------------------------------------------------------
#include <stddef.h>

namespace AnimDisk {
void init();
bool enter(char* msg, size_t n);
bool active();
}
