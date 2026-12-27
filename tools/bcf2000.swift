// Reads and writes presets of a Behringer BCF2000 over USB MIDI (macOS, no extra software needed).
//   swift tools/bcf2000.swift list                      MIDI ports
//   swift tools/bcf2000.swift backup <preset> <file>    save preset 1-32 to a new file
//   swift tools/bcf2000.swift load <file> <preset>      back up that preset, load the file into it, read it back and compare
// On an Apple Silicon Mac the BCF2000 often receives nothing over its own USB (its controls do arrive).  Then set it to mode S-1, connect
// its MIDI IN and OUT A to a USB-MIDI interface, and add the name of that interface (see 'list') as the last argument.
// A backup is an ordinary preset file: 'load' puts it back.  Nothing is stored in the BCF2000 unless every line was accepted.
import CoreMIDI
import Foundation

setvbuf(stdout, nil, _IONBF, 0)
func die(_ s: String) -> Never { print("ERROR: " + s); exit(1) }

// ---- MIDI in: collect complete SysEx messages ----
let lock = NSLock()
var inbox: [[UInt8]] = []
var partial: [UInt8] = []
func receive(_ bytes: UnsafeRawBufferPointer) {
  lock.lock(); defer { lock.unlock() }
  for b in bytes {
    if b >= 0xF8 { continue }                              // clock etc. may sit inside a SysEx
    if b == 0xF0 { partial = [b]; continue }
    if partial.isEmpty { continue }
    if b == 0xF7 { inbox.append(partial + [b]); partial = [] }
    else if b >= 0x80 { partial = [] }                     // broken off by another message
    else { partial.append(b) }
  }
}
func clearInbox() { lock.lock(); inbox = []; partial = []; lock.unlock() }
func next(_ timeout: Double) -> [UInt8]? {
  let end = Date().addingTimeInterval(timeout)
  while true {
    lock.lock(); let m = inbox.isEmpty ? nil : inbox.removeFirst(); lock.unlock()
    if let m = m { return m }
    if Date() >= end { return nil }
    usleep(500)
  }
}

// ---- ports ----
var client = MIDIClientRef(), outPort = MIDIPortRef(), inPort = MIDIPortRef()
guard MIDIClientCreateWithBlock("bcf2000" as CFString, &client, nil) == noErr,
      MIDIOutputPortCreate(client, "out" as CFString, &outPort) == noErr,
      MIDIInputPortCreateWithBlock(client, "in" as CFString, &inPort, { list, _ in
        for p in list.unsafeSequence() {
          let n = Int(p.pointee.length)
          let off = MemoryLayout<MIDIPacket>.offset(of: \MIDIPacket.data)!
          receive(UnsafeRawBufferPointer(start: UnsafeRawPointer(p) + off, count: n))
        }
      }) == noErr else { die("cannot open CoreMIDI") }

func name(_ e: MIDIEndpointRef) -> String {
  var s: Unmanaged<CFString>?
  return MIDIObjectGetStringProperty(e, kMIDIPropertyDisplayName, &s) == noErr ? (s?.takeRetainedValue() as String? ?? "?") : "?"
}
let dests = (0..<MIDIGetNumberOfDestinations()).map { MIDIGetDestination($0) }
let srcs = (0..<MIDIGetNumberOfSources()).map { MIDIGetSource($0) }
var dest = MIDIEndpointRef()
var dev: UInt8 = 0x7F
var port: String?                                        // part of a port name, from the command line

func send(_ cmd: UInt8, _ data: [UInt8] = []) {
  let msg: [UInt8] = [0xF0, 0x00, 0x20, 0x32, dev, 0x14, cmd] + data + [0xF7]
  let size = msg.count + 64
  let raw = UnsafeMutableRawPointer.allocate(byteCount: size, alignment: 8)
  defer { raw.deallocate() }
  let list = raw.bindMemory(to: MIDIPacketList.self, capacity: 1)
  let p = MIDIPacketListInit(list)
  _ = MIDIPacketListAdd(list, size, p, 0, msg.count, msg)
  if MIDISend(outPort, dest, list) != noErr { die("sending failed") }
}
func reply(_ cmd: UInt8, _ timeout: Double) -> [UInt8]? {  // data bytes of the next BCF2000 message with this command
  let end = Date().addingTimeInterval(timeout)
  while let m = next(max(0, end.timeIntervalSinceNow)) {
    if m.count >= 8, m[1] == 0x00, m[2] == 0x20, m[3] == 0x32, m[5] == 0x14, m[6] == cmd {
      if dev == 0x7F { dev = m[4] }
      if m[4] == dev { return Array(m[7..<(m.count - 1)]) }
    }
  }
  return nil
}
func text(_ b: ArraySlice<UInt8>) -> String { String(decoding: b, as: UTF8.self) }

func connect() {
  for s in srcs { MIDIPortConnectSource(inPort, s, nil) }
  let found = dests.filter {
    let n = name($0).uppercased()
    if let p = port { return n.contains(p.uppercased()) }
    return n.contains("BCF") || n.contains("B-CONTROL")
  }
  if found.isEmpty { die("no \(port ?? "BCF2000") among the MIDI outputs: " + (dests.isEmpty ? "(none)" : dests.map(name).joined(separator: ", "))) }
  for d in found {
    dest = d; dev = 0x7F; clearInbox()
    send(0x01)
    if let id = reply(0x02, 1.0) { print("Found: \(text(id[...])) on \"\(name(d))\", device ID \(dev + 1)"); return }
  }
  die("the MIDI port is there but the BCF2000 does not answer. Check standard B-Control mode (no emulation); on an Apple Silicon Mac see the top of this file")
}

// ---- preset <-> text ----
func readPreset(_ n: Int) -> [String] {
  clearInbox(); send(0x40, [UInt8(n - 1)])
  var lines: [String] = []
  while true {
    guard let d = reply(0x20, 3.0), d.count >= 2 else { die("reading preset \(n) stopped after \(lines.count) lines") }
    if Int(d[0]) << 7 | Int(d[1]) != lines.count { die("reading preset \(n): line \(lines.count) is missing") }
    lines.append(text(d[2...]))
    if lines.last!.hasPrefix("$end") { break }
  }
  if !lines[0].hasPrefix("$rev F") { die("reading preset \(n): unexpected first line \(lines[0])") }
  return lines
}
func backup(_ n: Int, _ file: String) {
  if FileManager.default.fileExists(atPath: file) { die("\(file) exists already, not overwritten") }
  let lines = readPreset(n)
  let out = lines.joined(separator: "\n") + "\n"
  do { try out.write(toFile: file, atomically: true, encoding: .utf8) } catch { die("cannot write \(file): \(error.localizedDescription)") }
  if (try? String(contentsOfFile: file, encoding: .utf8)) != out { die("\(file) was not written correctly") }
  print("Backup of preset \(n): \(lines.count) lines in \(file)")
}
func words(_ l: String) -> String {                        // one spelling per line, for comparing
  if l.contains(".name"), let a = l.firstIndex(of: "'"), let b = l.lastIndex(of: "'"), a < b {
    return ".name " + l[l.index(after: a)..<b].trimmingCharacters(in: .whitespaces)
  }
  return l.split(separator: " ").joined(separator: " ")
}
func sections(_ lines: [String]) -> [String: Set<String>] {
  var r: [String: Set<String>] = [:], cur = ""
  for l in lines.map(words) { if l.hasPrefix("$") { cur = l; r[cur] = [] } else { r[cur, default: []].insert(l) } }
  return r
}
func load(_ file: String, _ n: Int) {
  guard let t = try? String(contentsOfFile: file, encoding: .utf8) else { die("cannot read \(file)") }
  var lines = t.split(whereSeparator: \.isNewline).map { String($0).trimmingCharacters(in: .whitespaces) }
  lines = lines.filter { !$0.isEmpty && !$0.hasPrefix(";") && !$0.hasPrefix("$store") }
  guard lines.first?.hasPrefix("$rev F") == true, lines.last == "$end", lines.contains("$preset"), !lines.contains("$global")
    else { die("\(file) is not a BCF2000 preset file") }
  guard lines.allSatisfy({ $0.utf8.count < 500 && $0.utf8.allSatisfy { $0 >= 32 && $0 < 128 } }) else { die("\(file) has a line that cannot be sent") }
  let want = sections(lines)
  lines.insert("$store \(n)", at: lines.count - 1)

  connect()
  let f = DateFormatter(); f.locale = Locale(identifier: "en_US_POSIX"); f.dateFormat = "yyyyMMdd-HHmmss"
  backup(n, "bcf2000-preset\(n)-backup-\(f.string(from: Date())).bcl")

  clearInbox()
  for (i, l) in lines.enumerated() {
    let store = l.hasPrefix("$store")
    send(0x20, [UInt8(i >> 7), UInt8(i & 0x7F)] + Array(l.utf8))
    let state = store ? "preset \(n) may or may not have been written: check it, the backup is safe" : (l == "$end" ? "preset \(n) was already stored" : "nothing was stored")
    guard let r = reply(0x21, store ? 5.0 : 2.0) else { die("no answer to line \(i): \(l)  (\(state))") }
    guard r.count == 3, Int(r[0]) << 7 | Int(r[1]) == i else { die("unexpected answer to line \(i): \(l)  (\(state))") }
    if r[2] != 0 { die("BCL error \(r[2]) in line \(i): \(l)  (\(state))") }
  }
  print("Loaded: \(lines.count) lines, all accepted, stored as preset \(n)")
  usleep(300_000)
  send(0x22, [UInt8(n - 1)])
  usleep(300_000)

  let got = sections(readPreset(n))
  var bad = 0
  for (sec, ls) in want where !sec.hasPrefix("$rev") && !sec.hasPrefix("$end") {
    for l in ls where !l.hasPrefix(".init") && got[sec]?.contains(l) != true { bad += 1; print("  differs: \(sec): \(l)") }
  }
  if bad > 0 { die("\(bad) lines differ after reading back") }
  print("Read back and compared: OK. Preset \(n) is selected.")
}

// ---- main ----
var a = Array(CommandLine.arguments.dropFirst())
if a.count == 4 { port = a.removeLast() }
func preset(_ s: String) -> Int { if let n = Int(s), (1...32).contains(n) { return n }; die("preset must be 1-32") }
switch a.first {
case "list" where a.count == 1:
  print("outputs: " + dests.map(name).joined(separator: ", ")); print("inputs:  " + srcs.map(name).joined(separator: ", "))
case "backup" where a.count == 3: let n = preset(a[1]); connect(); backup(n, a[2])
case "load" where a.count == 3: load(a[1], preset(a[2]))
default: print("usage: swift tools/bcf2000.swift list | backup <preset> <file> | load <file> <preset>   [MIDI port name]"); exit(2)
}
