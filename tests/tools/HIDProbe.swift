// HIDProbe — host-side BLE harness for the HID-Bridge board.
//
// Why this exists: the device-side self test can prove the firmware built a
// correct GATT table, but it cannot prove a *host* sees it. macOS's Bluetooth
// pane cannot be scripted, so this tool takes the central role instead:
// scan -> connect -> discover HID service -> subscribe -> print the reports the
// board sends. Anything that fails here is a real cross-host defect; anything
// that only fails in the macOS pane is a host-profile issue and can be told
// apart from a firmware one.
//
// Run: 测试/tools/HIDProbe.app/Contents/MacOS/HIDProbe [seconds]

import AppKit
import Foundation
import CoreBluetooth

let targetName = "HID-Bridge-Test"
let scanSeconds = CommandLine.arguments.count > 1 ? (Double(CommandLine.arguments[1]) ?? 12) : 12

func ts() -> String {
    let f = DateFormatter()
    f.dateFormat = "HH:mm:ss.SSS"
    return f.string(from: Date())
}

let logPath = CommandLine.arguments.count > 2 ? CommandLine.arguments[2]
    : "/Users/allen/Documents/project/鼠标模拟/测试/logs/hidprobe.log"
let logHandle: FileHandle? = {
    FileManager.default.createFile(atPath: logPath, contents: nil)
    return FileHandle(forWritingAtPath: logPath)
}()

func log(_ s: String) {
    let line = "[\(ts())] \(s)\n"
    print(line, terminator: "")
    fflush(stdout)
    if let h = logHandle { h.write(line.data(using: .utf8)!) }
}

// Bluetooth SIG assigned UUIDs we care about.
let uuidHID = CBUUID(string: "1812")
let uuidDIS = CBUUID(string: "180A")
let uuidBattery = CBUUID(string: "180F")
let uuidReportMap = CBUUID(string: "2A4B")
let uuidHIDInfo = CBUUID(string: "2A4A")
let uuidReport = CBUUID(string: "2A4D")
let uuidProtocolMode = CBUUID(string: "2A4E")
let uuidHIDControl = CBUUID(string: "2A4C")

final class Probe: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    var central: CBCentralManager!
    var target: CBPeripheral?
    var seen: Set<UUID> = []
    var connected = false
    var reports = 0
    var servicesFound: [String] = []

    func start() {
        central = CBCentralManager(delegate: self, queue: nil,
                                   options: [CBCentralManagerOptionShowPowerAlertKey: true])
        // A silent delegate is the single most confusing failure mode here, so
        // poll the state out loud until CoreBluetooth answers.
        pollState(0)
    }

    func pollState(_ n: Int) {
        guard n < 15, central.state == .unknown else { return }
        log("STATE_POLL #\(n) state=\(central.state.rawValue) (0=unknown 5=poweredOn)")
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) { self.pollState(n + 1) }
    }

    func centralManagerDidUpdateState(_ c: CBCentralManager) {
        switch c.state {
        case .poweredOn:
            log("CB poweredOn, scanning \(Int(scanSeconds))s for \"\(targetName)\"")
            c.scanForPeripherals(withServices: nil,
                                 options: [CBCentralManagerScanOptionAllowDuplicatesKey: false])
            DispatchQueue.main.asyncAfter(deadline: .now() + scanSeconds) { self.finishScan() }
        case .unauthorized:
            log("FAIL CB unauthorized - Bluetooth permission for this bundle was denied")
            exit(3)
        case .poweredOff:
            log("FAIL CB poweredOff - turn Bluetooth on")
            exit(4)
        default:
            log("CB state=\(c.state.rawValue) waiting")
        }
    }

    func centralManager(_ c: CBCentralManager, didDiscover p: CBPeripheral,
                        advertisementData d: [String: Any], rssi RSSI: NSNumber) {
        let name = (d[CBAdvertisementDataLocalNameKey] as? String) ?? p.name ?? ""
        let connectable = (d[CBAdvertisementDataIsConnectable] as? NSNumber)?.boolValue ?? false
        let svcs = (d[CBAdvertisementDataServiceUUIDsKey] as? [CBUUID]) ?? []
        let svcList = svcs.map { $0.uuidString }.joined(separator: ",")
        let fresh = seen.insert(p.identifier).inserted
        if fresh || name.contains("HID") {
            log("ADV name=\"\(name)\" rssi=\(RSSI) connectable=\(connectable) svcs=[\(svcList)]")
        }
        guard target == nil, name == targetName else { return }
        target = p
        p.delegate = self
        log("MATCH \(name) id=\(p.identifier.uuidString) -> connecting")
        c.stopScan()
        c.connect(p, options: nil)
    }

    func centralManager(_ c: CBCentralManager, didConnect p: CBPeripheral) {
        connected = true
        log("CONNECT ok, discovering services")
        p.discoverServices(nil)
    }

    func centralManager(_ c: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) {
        log("FAIL didFailToConnect: \(error?.localizedDescription ?? "unknown")")
        exit(5)
    }

    func centralManager(_ c: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        log("DISCONNECT error=\(error?.localizedDescription ?? "none")")
    }

    var retriedHID = false

    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        if let e = error {
            log("discoverServices error: \(e.localizedDescription)")
            if !retriedHID {
                retriedHID = true
                log("RETRY explicit discoverServices([1812])")
                p.discoverServices([uuidHID])
                return
            }
            exit(6)
        }
        servicesFound = (p.services ?? []).map { $0.uuid.uuidString }
        log("SERVICES [\(servicesFound.joined(separator: ","))]")

        // Also discover characteristics of every service we did get. The
        // handles tell us where the table jumps: 180A starting at 14 and 180F at
        // 53 leaves 29..52 unaccounted for, which is exactly the handle range
        // the HID service was allocated - proof the host is skipping it rather
        // than the device never registering it.
        for s in (p.services ?? []) {
            p.discoverCharacteristics(nil, for: s)
        }

        let hasHID = (p.services ?? []).contains { $0.uuid == uuidHID }
        let hasDIS = (p.services ?? []).contains { $0.uuid == uuidDIS }
        let hasBAT = (p.services ?? []).contains { $0.uuid == uuidBattery }
        log("ASSERT hid1812=\(hasHID) dis180a=\(hasDIS) bat180f=\(hasBAT)")
        if !hasHID {
            if !retriedHID {
                // Distinguishes "the host does not have it in its cache" from
                // "the host refuses to expose it": an explicit discovery asks
                // for that one UUID and reports its own error.
                retriedHID = true
                log("RETRY explicit discoverServices([1812])")
                p.discoverServices([uuidHID])
                return
            }
            log("FAIL no HID service visible to host (even after explicit request)")
            exit(7)
        }
        for s in p.services ?? [] { p.discoverCharacteristics(nil, for: s) }
    }

    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        if let e = error { log("FAIL discoverChars: \(e.localizedDescription)"); return }
        for ch in s.characteristics ?? [] {
            var flags: [String] = []
            if ch.properties.contains(.notify) { flags.append("notify") }
            if ch.properties.contains(.read) { flags.append("read") }
            if ch.properties.contains(.write) || ch.properties.contains(.writeWithoutResponse) { flags.append("write") }
            log("CHAR svc=\(s.uuid.uuidString) \(ch.uuid.uuidString) [\(flags.joined(separator: "|"))]")

            if ch.uuid == uuidReportMap || ch.uuid == uuidHIDInfo ||
               ch.uuid == uuidProtocolMode { p.readValue(for: ch) }
            if ch.uuid == uuidReport && ch.properties.contains(.notify) {
                log("SUBSCRIBE report \(ch.uuid.uuidString)")
                p.setNotifyValue(true, for: ch)
            }
        }
    }

    func peripheral(_ p: CBPeripheral, didUpdateValueFor ch: CBCharacteristic, error: Error?) {
        if let e = error { log("FAIL value \(ch.uuid.uuidString): \(e.localizedDescription)"); return }
        let d = ch.value ?? Data()
        let hex = d.prefix(16).map { String(format: "%02X", $0) }.joined(separator: " ")
        if ch.uuid == uuidReportMap {
            log("ASSERT reportMap len=\(d.count)")
            log("REPORT_MAP_FIRST_BYTES \(hex)")
        } else if ch.uuid == uuidHIDInfo {
            log("ASSERT hidInfo len=\(d.count) bytes=[\(hex)]")
        } else if ch.uuid == uuidReport {
            reports += 1
            log("REPORT #\(reports) len=\(d.count) [\(hex)]")
        } else {
            log("VALUE \(ch.uuid.uuidString) len=\(d.count) [\(hex)]")
        }
    }

    func finishScan() {
        central.stopScan()
        if target == nil {
            log("FAIL scan finished, \"\(targetName)\" not seen (unique adv count=\(seen.count))")
            exit(8)
        }
        log("scan finished, connect in progress")
    }

    func report() {
        log("SUMMARY connected=\(connected) services=\(servicesFound.count) reports=\(reports)")
        if connected && reports > 0 {
            log("PASS host received \(reports) HID input reports")
            exit(0)
        } else if connected {
            log("PARTIAL link+GATT ok, but no HID report arrived")
            exit(9)
        } else {
            log("FAIL never connected")
            exit(10)
        }
    }
}

log("PROBE_START args=\(CommandLine.arguments) log=\(logPath)")
// CoreBluetooth only hands out callbacks once the process is a fully launched
// AppKit application. A bare RunLoop.main.run() is enough on some machines and
// silently silent on others, which is exactly what bit us here.
let app = NSApplication.shared
app.setActivationPolicy(.accessory)
app.finishLaunching()
let probe = Probe()
DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) {
    log("creating CBCentralManager")
    probe.start()
}
// Hard ceiling so the tool always terminates in CI.
DispatchQueue.main.asyncAfter(deadline: .now() + scanSeconds + 25) {
    log("TIMEOUT reached")
    probe.report()
}
app.run()
