// HIDClicker — a minimal UI automation helper for the HID-Bridge test loop.
//
// Why: macOS keeps the Bluetooth pairing entry point inside System Settings,
// and the only scripting surface for it is the Accessibility API. That API is
// gated behind a one-time TCC grant, so this tool exists to (a) ask for that
// grant with a proper prompt and (b) afterwards perform clicks and keystrokes
// on request, so nobody has to hand-drive the Bluetooth pane again.
//
// Usage (always launched through the .app bundle so TCC files it by bundle id):
//   --check              exit 0 if Accessibility is already granted
//   --trust              show the system prompt that adds this app to the list
//   --click X Y          click at screen coordinates (top-left origin, points)
//   --move X Y           move the pointer only
//   --key CODE [MODS]    post a key down/up; MODS = comma list of cmd,shift,opt,ctrl
//   --type TEXT          type a literal string (US layout, best effort)

import Cocoa
import ApplicationServices

// Everything goes to a log file as well: the app is launched through
// LaunchServices (`open -n --args ...`), so stdout is not connected to the
// calling shell and print() alone would be invisible.
freopen("/tmp/hidclicker.log", "a", stdout)
setvbuf(stdout, nil, _IOLBF, 0)
print("--- \(Date()) args=\(CommandLine.arguments.dropFirst())")

func trusted() -> Bool { return AXIsProcessTrusted() }

func postMouse(_ type: CGEventType, _ p: CGPoint) {
    let e = CGEvent(mouseEventSource: nil, mouseType: type,
                    mouseCursorPosition: p, mouseButton: .left)
    e?.post(tap: .cghidEventTap)
}

func click(_ x: Double, _ y: Double) {
    let p = CGPoint(x: x, y: y)
    postMouse(.mouseMoved, p)
    usleep(150_000)
    postMouse(.leftMouseDown, p)
    usleep(80_000)
    postMouse(.leftMouseUp, p)
    usleep(150_000)
}

func flag(_ name: String) -> CGEventFlags {
    switch name {
    case "cmd": return .maskCommand
    case "shift": return .maskShift
    case "opt": return .maskAlternate
    case "ctrl": return .maskControl
    default: return []
    }
}

func key(_ code: CGKeyCode, _ mods: [String]) {
    var flags: CGEventFlags = []
    for m in mods { flags.insert(flag(m)) }
    let src = CGEventSource(stateID: .hidSystemState)
    let down = CGEvent(keyboardEventSource: src, virtualKey: code, keyDown: true)
    let up = CGEvent(keyboardEventSource: src, virtualKey: code, keyDown: false)
    down?.flags = flags
    up?.flags = flags
    down?.post(tap: .cghidEventTap)
    usleep(40_000)
    up?.post(tap: .cghidEventTap)
}

func type(_ text: String) {
    let src = CGEventSource(stateID: .hidSystemState)
    for ch in text.utf16 {
        var c = ch
        guard let down = CGEvent(keyboardEventSource: src, virtualKey: 0, keyDown: true),
              let up = CGEvent(keyboardEventSource: src, virtualKey: 0, keyDown: false) else { continue }
        down.keyboardSetUnicodeString(stringLength: 1, unicodeString: &c)
        up.keyboardSetUnicodeString(stringLength: 1, unicodeString: &c)
        down.post(tap: .cghidEventTap)
        usleep(8_000)
        up.post(tap: .cghidEventTap)
        usleep(8_000)
    }
}

let args: [String] = {
    let direct = Array(CommandLine.arguments.dropFirst())
    if !direct.isEmpty { return direct }
    // LaunchServices strips --args under the sandbox this test harness runs in,
    // so fall back to a command file written by the caller.
    if let s = try? String(contentsOfFile: "/tmp/hidclicker.cmd", encoding: .utf8) {
        return s.split(whereSeparator: { $0 == " " || $0 == "\n" }).map(String.init)
    }
    return []
}()

if args.contains("--check") {
    let ok = trusted()
    print(ok ? "TRUSTED" : "NOT_TRUSTED")
    exit(ok ? 0 : 1)
}

if args.contains("--trust") {
    // The prompt only appears once per app; afterwards the switch lives in
    // System Settings > Privacy & Security > Accessibility.
    let opts = [kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String: true]
    let ok = AXIsProcessTrustedWithOptions(opts as CFDictionary)
    print("prompted trusted=\(ok)")
    exit(0)
}

if let i = args.firstIndex(of: "--move"), args.count > i + 2,
   let x = Double(args[i + 1]), let y = Double(args[i + 2]) {
    guard trusted() else { print("NOT_TRUSTED"); exit(1) }
    postMouse(.mouseMoved, CGPoint(x: x, y: y))
    print("moved \(x),\(y)")
    exit(0)
}

if let i = args.firstIndex(of: "--click"), args.count > i + 2,
   let x = Double(args[i + 1]), let y = Double(args[i + 2]) {
    guard trusted() else { print("NOT_TRUSTED"); exit(1) }
    click(x, y)
    print("clicked \(x),\(y)")
    exit(0)
}

if let i = args.firstIndex(of: "--key"), args.count > i + 1, let code = UInt16(args[i + 1]) {
    guard trusted() else { print("NOT_TRUSTED"); exit(1) }
    let mods = args.count > i + 2 ? args[i + 2].split(separator: ",").map(String.init) : []
    key(code, mods)
    print("key \(code) mods=\(mods)")
    exit(0)
}

if let i = args.firstIndex(of: "--type"), args.count > i + 1 {
    guard trusted() else { print("NOT_TRUSTED"); exit(1) }
    type(args[i + 1])
    print("typed \(args[i + 1].count) chars")
    exit(0)
}

print("usage: --check | --trust | --click X Y | --move X Y | --key CODE [mods] | --type TEXT")
exit(2)
