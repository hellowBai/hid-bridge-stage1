// btpair — drive a real system-level Bluetooth pairing for a BLE HID device.
//
// Why this exists: the pairing entry point that makes macOS treat a BLE device
// as a system keyboard lives in bluetoothd, not in CoreBluetooth. CoreBluetooth
// centrals never run SMP bonding, so a probe built on CBCentralManager can
// connect and read services but can never produce a bonded, encrypted link —
// which is exactly what HID over GATT needs.
//
// IOBluetoothDevicePair is the same public API System Settings drives when you
// click a device in the Bluetooth pane. Unlike UI scripting it needs neither
// Accessibility rights nor a foreground window, so the whole pairing step can
// run unattended.
//
// Usage: btpair <address>            e.g. btpair cd-68-c7-83-9f-ed
//        btpair --list               enumerate paired devices
//
// Exit codes: 0 paired, 1 pairing failed, 2 bad address/device, 3 timeout.

import Foundation
import IOBluetooth

// Launched through LaunchServices (`open -n BTPair.app`) so TCC files the
// Bluetooth grant against a real bundle; that means stdout is detached and
// --args does not survive the sandbox, hence the log file + command file.
freopen("/tmp/btpair.log", "a", stdout)
setvbuf(stdout, nil, _IOLBF, 0)

func log(_ s: String) {
    print(s)
    fflush(stdout)
}

let args: [String] = {
    let direct = Array(CommandLine.arguments.dropFirst())
    if !direct.isEmpty { return direct }
    if let s = try? String(contentsOfFile: "/tmp/btpair.cmd", encoding: .utf8) {
        return s.split(whereSeparator: { $0 == " " || $0 == "\n" }).map(String.init)
    }
    return []
}()
guard let target = args.first else {
    log("usage: btpair <address> | --list")
    exit(2)
}

if target == "--list" {
    let paired = IOBluetoothDevice.pairedDevices() as? [IOBluetoothDevice] ?? []
    log("PAIRED count=\(paired.count)")
    for d in paired {
        log("  \(d.addressString ?? "?")  name=\(d.name ?? "?")  connected=\(d.isConnected())")
    }
    exit(0)
}

// The address is whichever argument is not a flag, so "--pair <addr>",
// "--connect <addr>" and a bare "<addr>" all work.
var pairTarget = args.first(where: { !$0.hasPrefix("--") }) ?? ""
let addr = pairTarget.replacingOccurrences(of: ":", with: "-").lowercased()

// IOBluetoothDevice(addressString:) fabricates a *new* record that knows nothing
// about the bonded device, and connecting to it fails with 0x04 (page timeout).
// Always prefer the object the system already holds for that address.
func knownDevice(_ a: String) -> IOBluetoothDevice? {
    let paired = IOBluetoothDevice.pairedDevices() as? [IOBluetoothDevice] ?? []
    for d in paired where (d.addressString ?? "").lowercased() == a {
        return d
    }
    return nil
}

guard let device = knownDevice(addr) ?? IOBluetoothDevice(addressString: addr) else {
    log("FAIL bad address: \(target)")
    exit(2)
}

log("DEVICE addr=\(device.addressString ?? "?") name=\(device.name ?? "?") paired=\(device.isPaired()) connected=\(device.isConnected())")

// --connect opens a link with the bond that already exists, which is what the
// system does when you click an already-paired device in the Bluetooth pane.
if args.contains("--connect") {
    let rc = device.openConnection()
    log("CONNECT openConnection rc=\(rc)")
    for _ in 0..<12 {
        Thread.sleep(forTimeInterval: 0.5)
        if device.isConnected() { break }
    }
    log("CONNECT result connected=\(device.isConnected()) paired=\(device.isPaired())")
    exit(device.isConnected() ? 0 : 1)
}

final class PairDelegate: NSObject, IOBluetoothDevicePairDelegate {
    var finished = false

    func devicePairingStarted(_ sender: Any!) {
        log("PAIR started")
    }

    func devicePairingFinished(_ sender: Any!, error: IOReturn) {
        finished = true
        // 0 == kIOReturnSuccess
        log("PAIR finished error=\(error) (0x\(String(error, radix: 16)))")
        if let d = (sender as? IOBluetoothDevicePair)?.device() {
            log("PAIR result paired=\(d.isPaired()) connected=\(d.isConnected())")
        }
        exit(error == 0 ? 0 : 1)
    }

    func devicePairingPINCodeRequest(_ sender: Any!) {
        log("PAIR pinecode requested")
    }

    // Numeric comparison (BLE Secure Connections, Just Works variant).
    func devicePairingUserConfirmationRequest(_ sender: Any!, numericValue: BluetoothNumericValue) {
        log("PAIR user-confirm value=\(numericValue)")
        (sender as? IOBluetoothDevicePair)?.replyUserConfirmation(true)
    }

    func devicePairingUserPasskeyNotification(_ sender: Any!, passkey: BluetoothPasskey) {
        log("PAIR passkey notify \(passkey)")
    }

    func devicePairingKeypressNotification(_ sender: Any!, type: BluetoothKeypressNotificationTypes) {
        log("PAIR keypress \(type.rawValue)")
    }

    func devicePairingConnected(_ sender: Any!) {
        log("PAIR link connected")
    }

    func devicePairingDisconnected(_ sender: Any!) {
        log("PAIR link disconnected")
    }

    func devicePairingLMPVersionNotification(_ sender: Any!, version: BluetoothLMPVersions) {}
    func devicePairingSDPFinished(_ sender: Any!) {}
    func devicePairingNewDefaultLinkKey(_ sender: Any!, linkKey: UnsafePointer<BluetoothKey>!) {}
    func devicePairingNewLinkKey(_ sender: Any!, linkKey: UnsafePointer<BluetoothKey>!) {
        log("PAIR new link key")
    }
}

let delegate = PairDelegate()
let pairer = IOBluetoothDevicePair(device: device)
pairer?.delegate = delegate

// If it is already bonded, drop the stale bond first: a bond the device forgot
// is worse than no bond, it makes S-Mac turn every connect into a failure.
if device.isPaired() {
    // A stale bond (host remembers a key the device lost) makes every connect
    // fail at SMP. Removing bonds needs a C entry point that is not exposed to
    // Swift, so we just note it and still attempt the pair: macOS re-negotiates
    // when the device asks for encryption with a key it no longer has.
    log("NOTE already paired — attempting re-pair over the existing bond")
}

log("PAIR begin for \(addr)")
let rc = pairer?.start()
log("PAIR start rc=\(rc.map { String($0) } ?? "nil")")

// Hard ceiling so CI never hangs on a silent bluetoothd.
DispatchQueue.main.asyncAfter(deadline: .now() + 30) {
    if !delegate.finished {
        log("PAIR timeout after 30s")
        exit(3)
    }
}

RunLoop.main.run()
