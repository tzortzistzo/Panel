// Core.swift: what Flux knows about this Mac. One background queue reads; the main thread shows.
import AppKit
import Combine
import CryptoKit
import IOKit
import IOKit.ps
import IOKit.pwr_mgt
import ServiceManagement
import SwiftUI
import UserNotifications

let FLUX_VERSION = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "1.0.0"

struct Battery {
    var ok = false, pct = 0, charging = false, plugged = false, full = false
    var watts = 0.0            // into the battery (+) or out of it (-)
    var inWatts = Double.nan   // what the charger delivers now
    var adapterW = 0, adapterName = "", volts = 0.0, amps = 0.0, adapterV = 0.0, adapterA = 0.0
    var design = 0, fullNow = 0, now = 0, cycles = 0, temp = Double.nan, minutes = -1
    var serial = ""
    var health: Double { design > 0 && fullNow > 0 ? min(100, Double(fullNow) / Double(design) * 100) : .nan }
}
struct Fan: Identifiable { var id = 0, rpm = 0.0, target = 0.0, min = 0.0, max = 0.0, state = 0
    var pct: Double { max > min ? Swift.max(0, Swift.min(100, (rpm - min) / (max - min) * 100)) : 0 } }
struct Mem { var used = 0.0, app = 0.0, wired = 0.0, comp = 0.0, cached = 0.0, total = 0.0, swap = 0.0, level = 1 }
struct AppUse: Identifiable { var id = 0, name = "", icon: NSImage? = nil, cpu = 0.0, watts = 0.0, mem = 0.0, procs = 0, regular = false }
struct Snap {
    var bat = Battery(), fans: [Fan] = [], mem = Mem()
    var temps: [Sensor: Double] = [:]
    var cores: [Double] = [], cpu = 0.0, gpu = Double.nan, sysW = Double.nan
    func t(_ s: Sensor) -> Double { temps[s] ?? .nan }
}
enum Sensor: String, Codable, CaseIterable, Identifiable {
    case chip = "Chip (hotter of CPU, GPU)", cpu = "CPU average", cpuMax = "CPU hottest core", gpu = "GPU average", battery = "Battery", ssd = "SSD"
    var id: String { rawValue }
}

// MARK: fan curves
struct CurvePt: Codable, Equatable { var t: Double, p: Double }          // deg C, 0..100 % between the fan's lowest and highest speed
struct Curve: Codable, Identifiable, Equatable {
    var id = UUID(), name = "", sensor = Sensor.chip, pts: [CurvePt] = [], builtin = false
    func pct(_ t: Double) -> Double {
        guard let a = pts.first, let z = pts.last else { return 0 }
        if t <= a.t { return a.p }
        if t >= z.t { return z.p }
        for i in 1..<pts.count where t <= pts[i].t {
            let l = pts[i - 1], r = pts[i]
            return l.p + (r.p - l.p) * (t - l.t) / Swift.max(0.1, r.t - l.t)
        }
        return z.p
    }
    mutating func tidy() {                                                // rising in both directions, always
        pts = pts.map { CurvePt(t: Swift.min(100, Swift.max(30, $0.t)), p: Swift.min(100, Swift.max(0, $0.p))) }.sorted { $0.t < $1.t }
        for i in 1..<Swift.max(1, pts.count) { pts[i].p = Swift.max(pts[i].p, pts[i - 1].p) }
        name = String(name.prefix(24))
    }
}
func pts(_ a: [(Double, Double)]) -> [CurvePt] { a.map { CurvePt(t: $0.0, p: $0.1) } }
let builtins = [
    Curve(id: UUID(uuidString: "00000000-0000-0000-0000-000000000001")!, name: "Quiet", pts: pts([(65, 0), (75, 12), (85, 35), (92, 65), (98, 100)]), builtin: true),
    Curve(id: UUID(uuidString: "00000000-0000-0000-0000-000000000002")!, name: "Balanced", pts: pts([(55, 0), (65, 18), (75, 42), (85, 72), (93, 100)]), builtin: true),
    Curve(id: UUID(uuidString: "00000000-0000-0000-0000-000000000003")!, name: "Cool", pts: pts([(45, 12), (55, 32), (65, 58), (75, 84), (85, 100)]), builtin: true),
]
enum FanMode: String, Codable, CaseIterable { case auto = "Auto", curve = "Curve", fixed = "Fixed", max = "Max" }
struct FanSet: Codable, Equatable { var mode = FanMode.auto, curve = builtins[1].id, pct = 40.0 }
struct FanCfg: Codable, Equatable {
    var linked = true, set = [FanSet(), FanSet()], custom: [Curve] = []
    var curves: [Curve] { builtins + custom }
    func curve(_ id: UUID) -> Curve { curves.first { $0.id == id } ?? builtins[1] }
    func of(_ i: Int) -> FanSet { linked ? set[0] : set[Swift.min(i, set.count - 1)] }
}
// one fan's own memory while it follows a curve: smooth temperature, quick up and slow down, and when it was let go
struct Follow {
    var t = Double.nan, pct = 0.0, on = false, since = Date.distantPast
    mutating func step(_ c: Curve, _ temp: Double, _ dt: Double) -> Double? {      // nil: leave it to macOS
        guard temp.isFinite, let first = c.pts.first else { return nil }
        t = t.isFinite ? t + (temp - t) * Swift.min(1, dt / (temp > t ? 4 : 12)) : temp
        let quiet = first.p < 0.5
        if quiet {                       // below its first point a curve that starts at 0 lets macOS switch the fans off
            if !on, t >= first.t { on = true; since = Date() }
            else if on, t < first.t - 5, Date().timeIntervalSince(since) > 45 { on = false; since = Date() }
            if !on { pct = 0; return nil }
        } else { on = true }
        let want = c.pct(t)
        pct = want > pct ? Swift.min(want, pct + 12 * dt) : Swift.max(want, pct - 3 * dt)
        return pct
    }
}

// MARK: reading
final class Reader {
    private var cpuK: [String] = [], gpuK: [String] = [], batK: [String] = [], ssdK: [String] = []
    private(set) var allT: [String] = []
    private var ready = false
    var nfan = 0
    func open() {
        guard !ready, smc_open() == 1 else { return }
        ready = true
        let n = smc_num("FNum")
        nfan = n.isFinite ? min(4, Int(n)) : 0
        var k = [CChar](repeating: 0, count: 5)
        for i in 0..<smc_count() where smc_key_at(i, &k) == 1 && k[0] == 84 {
            let s = String(cString: k), v = smc_num(s)
            if v > 5 && v < 130 { allT.append(s) }
        }
        let has = Set(allT)
        // the cores' own sensors on the M4 family; another chip: everything in the same group
        let m4 = ["Te05", "Te09", "Te0H", "Te0S", "Tp01", "Tp05", "Tp09", "Tp0D", "Tp0V", "Tp0Y", "Tp0b", "Tp0e"].filter(has.contains)
        cpuK = m4.count >= 4 ? m4 : allT.filter { $0.hasPrefix("Tp") || $0.hasPrefix("Te") }
        gpuK = allT.filter { $0.hasPrefix("Tg") }
        batK = allT.filter { $0.hasPrefix("TB") }
        ssdK = allT.filter { $0.hasPrefix("TH") }
    }
    private func vals(_ k: [String]) -> [Double] { k.map { smc_num($0) }.filter { $0 > 5 && $0 < 130 } }
    func temps() -> [Sensor: Double] {
        open()
        var o: [Sensor: Double] = [:]
        let c = vals(cpuK), g = vals(gpuK)
        if !c.isEmpty { o[.cpu] = c.reduce(0, +) / Double(c.count); o[.cpuMax] = c.max() }
        if !g.isEmpty { o[.gpu] = g.reduce(0, +) / Double(g.count) }
        if let m = [o[.cpu], o[.gpu]].compactMap({ $0 }).max() { o[.chip] = m }
        if let b = vals(batK).max() { o[.battery] = b }
        if let s = vals(ssdK).max() { o[.ssd] = s }
        return o
    }
    func fans() -> [Fan] {
        open()
        return (0..<nfan).map { i in
            func n(_ s: String) -> Double { let v = smc_num("F\(i)\(s)"); return v.isFinite ? v : 0 }
            return Fan(id: i, rpm: n("Ac"), target: n("Tg"), min: n("Mn"), max: n("Mx"))
        }
    }
    func systemWatts() -> Double { open(); return smc_num("PSTR") }
    func battery() -> Battery {
        var b = Battery()
        let s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"))
        guard s != 0 else { return b }
        defer { IOObjectRelease(s) }
        var u: Unmanaged<CFMutableDictionary>?
        guard IORegistryEntryCreateCFProperties(s, &u, kCFAllocatorDefault, 0) == KERN_SUCCESS, let d = u?.takeRetainedValue() as? [String: Any] else { return b }
        func i(_ k: String, _ e: [String: Any]? = nil) -> Int { ((e ?? d)[k] as? NSNumber).map { Int(truncatingIfNeeded: $0.int64Value) } ?? 0 }
        b.ok = true
        let cap = i("CurrentCapacity"), mx = i("MaxCapacity")
        b.pct = mx > 0 ? Int((Double(cap) / Double(mx) * 100).rounded()) : cap
        b.charging = (d["IsCharging"] as? Bool) ?? false
        b.plugged = (d["ExternalConnected"] as? Bool) ?? false
        b.full = (d["FullyCharged"] as? Bool) ?? false
        b.volts = Double(i("Voltage")) / 1000
        b.amps = Double(d["InstantAmperage"] != nil ? i("InstantAmperage") : i("Amperage")) / 1000
        b.watts = b.volts * b.amps
        b.design = i("DesignCapacity"); b.cycles = i("CycleCount")
        b.fullNow = i("NominalChargeCapacity") > 0 ? i("NominalChargeCapacity") : i("AppleRawMaxCapacity")
        b.now = i("AppleRawCurrentCapacity")
        let t = i("Temperature")
        if t > 0 { b.temp = Double(t) / 100 }
        let left = i("TimeRemaining")
        b.minutes = left > 0 && left < 6000 ? left : -1
        b.serial = d["Serial"] as? String ?? ""
        if b.plugged, let a = d["AdapterDetails"] as? [String: Any] {
            b.adapterW = i("Watts", a)
            b.adapterName = a["Name"] as? String ?? a["Description"] as? String ?? ""
            b.adapterV = Double(i("AdapterVoltage", a)) / 1000; b.adapterA = Double(i("Current", a)) / 1000
        }
        if b.plugged {
            if let p = d["PowerTelemetryData"] as? [String: Any], i("SystemPowerIn", p) > 0 { b.inWatts = Double(i("SystemPowerIn", p)) / 1000 }
            else { let p = smc_num("PDTR"); if p > 0 { b.inWatts = p } }
        }
        return b
    }
    func gpu() -> Double {
        var it: io_iterator_t = 0, best = Double.nan
        guard IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOAccelerator"), &it) == KERN_SUCCESS else { return best }
        defer { IOObjectRelease(it) }
        while case let s = IOIteratorNext(it), s != 0 {
            if let p = IORegistryEntryCreateCFProperty(s, "PerformanceStatistics" as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? [String: Any],
               let v = p["Device Utilization %"] as? NSNumber { best = v.doubleValue }
            IOObjectRelease(s)
        }
        return best
    }
    func mem() -> Mem {
        var m = Mem()
        _ = hw_mem(&m.used, &m.app, &m.wired, &m.comp, &m.cached, &m.total)
        var sw = xsw_usage(), l = MemoryLayout<xsw_usage>.size
        if sysctlbyname("vm.swapusage", &sw, &l, nil, 0) == 0 { m.swap = Double(sw.xsu_used) / 1_073_741_824 }
        var lv: Int32 = 1
        l = 4
        if sysctlbyname("kern.memorystatus_vm_pressure_level", &lv, &l, nil, 0) == 0 { m.level = Int(lv) }
        return m
    }
    func cores() -> [Double] { var a = [Double](repeating: 0, count: 64); let n = hw_cores(&a, 64); return Array(a.prefix(Int(n))) }
}

func sysctlStr(_ k: String) -> String {
    var n = 0
    guard sysctlbyname(k, nil, &n, nil, 0) == 0, n > 0 else { return "" }
    var b = [CChar](repeating: 0, count: n)
    sysctlbyname(k, &b, &n, nil, 0)
    return String(cString: b)
}
@discardableResult func run(_ exe: String, _ a: [String]) -> (Int32, String) {
    let p = Process(), o = Pipe()
    p.executableURL = URL(fileURLWithPath: exe); p.arguments = a; p.standardOutput = o; p.standardError = FileHandle.nullDevice
    do { try p.run() } catch { return (-1, "") }
    let d = o.fileHandleForReading.readDataToEndOfFile()
    p.waitUntilExit()
    return (p.terminationStatus, String(decoding: d, as: UTF8.self))
}

struct LogLine: Identifiable { let id = UUID(); var at: Date, warn: Bool, text: String, why: String }
struct Health: Identifiable { let id: String; var state: Int, text: String }      // 0 learning, 1 fine, 2 worth a look, 3 a fault
struct Info { var model = "", chip = "", serial = "", os = "", ram = "", cores = "" }

// MARK: the model
final class Model: ObservableObject {
    static let shared = Model()
    @Published var s = Snap()
    @Published var hist: [(Date, Double, Double, Double)] = []            // time, chip temp, system watts, mean fan rpm
    @Published var apps: [AppUse] = []
    @Published var page = 0
    @Published var cfg = FanCfg() { didSet { if cfg != oldValue { saveCfg() } } }
    @Published var edit: UUID? = nil                                      // the curve on the graph
    @Published var helper = 0                                             // 0 not installed, 1 answers, 2 older than this Flux
    @Published var fanNote = ""
    @Published var log: [LogLine] = []
    @Published var ssd = SsdS()
    @Published var awakeUntil: Date? = nil
    @Published var awakeOn = false
    @Published var awakePid: Int32 = 0
    @Published var awakeName = ""
    @Published var upd = ""                                               // the updater's line
    @Published var updVer = ""
    @Published var disk = (free: 0.0, total: 0.0)
    @AppStorage("mbTemp") var mbTemp = true { willSet { objectWillChange.send() } }
    @AppStorage("mbWatt") var mbWatt = true { willSet { objectWillChange.send() } }
    @AppStorage("mbFan") var mbFan = false { willSet { objectWillChange.send() } }
    @AppStorage("mbBat") var mbBat = false { willSet { objectWillChange.send() } }
    @AppStorage("alerts") var alerts = true { willSet { objectWillChange.send() } }
    @AppStorage("awakeScreen") var awakeScreen = false { willSet { objectWillChange.send() } }
    @AppStorage("autoCheck") var autoCheck = true { willSet { objectWillChange.send() } }
    var info = Info()
    var demo = false
    var visible = false                                                   // the window or the popover is open
    let rd = Reader()
    let q = DispatchQueue(label: "flux.read", qos: .utility)
    private var timer: DispatchSourceTimer?
    private var follow = [Follow(), Follow(), Follow(), Follow()]
    private var lastTick = Date(), lastApps = Date.distantPast, lastSlow = Date.distantPast, lastHist = Date.distantPast, lastFull = Date.distantPast
    private var was: [Int32: (UInt64, UInt64)] = [:], wasAt = Date()
    private var asleep = false, sentAuto = false, helperMiss = 0
    private var idS: IOPMAssertionID = 0, idD: IOPMAssertionID = 0
    private var bad: [String: Date] = [:], told: Set<String> = []
    var onTick: (() -> Void)?

    var dir: URL {
        let u = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("Flux")
        try? FileManager.default.createDirectory(at: u, withIntermediateDirectories: true)
        return u
    }
    func start() {
        if let d = UserDefaults.standard.data(forKey: "fans"), var c = try? JSONDecoder().decode(FanCfg.self, from: d) {
            while c.set.count < 2 { c.set.append(FanSet()) }
            for i in c.custom.indices { c.custom[i].tidy(); c.custom[i].builtin = false }
            c.custom.removeAll { $0.pts.count < 2 }
            cfg = c
        }
        edit = cfg.set[0].curve
        add("Flux \(FLUX_VERSION) started")
        let c = NSWorkspace.shared.notificationCenter
        c.addObserver(forName: NSWorkspace.willSleepNotification, object: nil, queue: .main) { [weak self] _ in self?.sleep(true) }
        c.addObserver(forName: NSWorkspace.didWakeNotification, object: nil, queue: .main) { [weak self] _ in self?.sleep(false) }
        q.async { self.readInfo() }
        let t = DispatchSource.makeTimerSource(queue: q)
        t.schedule(deadline: .now(), repeating: 2, leeway: .milliseconds(300))
        t.setEventHandler { [weak self] in self?.tick() }
        t.resume()
        timer = t
    }
    private func sleep(_ on: Bool) {
        q.async {
            self.asleep = on
            if on { self.fand("A") }
            else { for i in 0..<4 { self.follow[i] = Follow() }; self.sentAuto = false }
        }
    }
    func quit() { asleep = true; if helper != 0 { fand("A") }; awake(false) }     // not through q: a reading may be waiting for the main thread
    private var helperUp = false
    private func saveCfg() { if !demo, let d = try? JSONEncoder().encode(cfg) { UserDefaults.standard.set(d, forKey: "fans") } }
    func add(_ t: String, why: String = "", warn: Bool = false) {
        DispatchQueue.main.async {
            self.log.insert(LogLine(at: Date(), warn: warn, text: t, why: why), at: 0)
            if self.log.count > 200 { self.log.removeLast() }
        }
        guard !demo else { return }
        q.async {
            let f = self.dir.appendingPathComponent("flux.log")
            let line = "\(stamp.string(from: Date()))  \(warn ? "warn" : "info")  \(t)\(why.isEmpty ? "" : "\n                     > \(why)")\n"
            if let sz = try? f.resourceValues(forKeys: [.fileSizeKey]).fileSize, sz > 2_000_000 {
                let old = self.dir.appendingPathComponent("flux.old.log")
                try? FileManager.default.removeItem(at: old); try? FileManager.default.moveItem(at: f, to: old)
            }
            if let h = try? FileHandle(forWritingTo: f) { h.seekToEndOfFile(); h.write(Data(line.utf8)); try? h.close() }
            else { try? Data(line.utf8).write(to: f) }
        }
    }

    // every two seconds: only what somebody looks at, and the fans when they follow a curve
    private func tick() {
        guard !asleep else { return }
        let now = Date(), dt = min(10, now.timeIntervalSince(lastTick))
        lastTick = now
        let c = DispatchQueue.main.sync { (cfg: self.cfg, vis: self.visible, page: self.page, bar: self.mbTemp || self.mbWatt || self.mbFan || self.mbBat) }
        let driving = (0..<max(1, rd.nfan)).contains { c.cfg.of($0).mode != .auto }
        // nobody looks and nothing is driven: every 10 seconds is plenty
        if !c.vis && !driving && now.timeIntervalSince(lastFull) < (c.bar ? 5 : 10) { return }
        lastFull = now
        var n = Snap()
        n.temps = rd.temps(); n.fans = rd.fans(); n.bat = rd.battery(); n.sysW = rd.systemWatts()
        n.mem = rd.mem(); n.cores = rd.cores(); n.gpu = rd.gpu()
        n.cpu = n.cores.isEmpty ? 0 : n.cores.reduce(0, +) / Double(n.cores.count)
        fans(&n, c.cfg, dt)
        if c.vis && c.page == 3 || now.timeIntervalSince(lastApps) > 60 { appsRead() }
        if now.timeIntervalSince(lastSlow) > 900 { lastSlow = now; slow(n) }
        let addH = now.timeIntervalSince(lastHist) >= 10
        if addH { lastHist = now }
        DispatchQueue.main.async {
            self.s = n
            if addH {
                let r = n.fans.isEmpty ? 0 : n.fans.map(\.rpm).reduce(0, +) / Double(n.fans.count)
                self.hist.append((now, n.t(.chip), n.sysW, r))
                if self.hist.count > 360 { self.hist.removeFirst() }
            }
            self.awakeTick(); self.watch(); self.onTick?()
        }
    }

    // MARK: fans
    @discardableResult private func fand(_ cmd: String) -> [String]? {
        var o = [CChar](repeating: 0, count: 512)
        guard hw_fand(cmd + "\n", &o, 512) == 1 else { return nil }
        return String(cString: o).split(separator: " ").map { $0.trimmingCharacters(in: .whitespacesAndNewlines) }
    }
    private func fans(_ n: inout Snap, _ c: FanCfg, _ dt: Double) {
        guard !n.fans.isEmpty else { return }
        var want = [Double](repeating: 0, count: n.fans.count), any = false
        for i in n.fans.indices {
            let f = n.fans[i], st = c.of(i)
            var p: Double?
            switch st.mode {
            case .auto: p = nil; follow[i] = Follow()
            case .fixed: p = st.pct; follow[i] = Follow()
            case .max: p = 100; follow[i] = Follow()
            case .curve: let cv = c.curve(st.curve); p = follow[i].step(cv, n.t(cv.sensor), dt)
            }
            if st.mode != .auto { any = true }
            if let p { want[i] = (f.min + (f.max - f.min) * p / 100).rounded() }
        }
        let a: [String]?
        if any { a = fand("S " + want.map { String(Int($0)) }.joined(separator: " ")); sentAuto = false }
        else if !sentAuto { a = fand("A"); if a != nil { sentAuto = true } }
        else { a = fand("Q") }
        var st = 0, note = ""
        if let a, a.count > 2 + n.fans.count * 5 {
            st = Int(a[1]) == 1 ? 1 : 2
            for i in n.fans.indices { n.fans[i].state = Int(a[3 + i * 5]) ?? 0 }
            note = a.last ?? ""
        }
        if a == nil { helperMiss += 1 } else { helperMiss = 0 }
        if st == 0 && helperMiss < 3 && helperUp { return }
        helperUp = st != 0
        if !helperUp { sentAuto = false }
        DispatchQueue.main.async {
            if self.helper != st { self.helper = st }
            if self.fanNote != note {
                self.fanNote = note
                if note == "refused" {
                    self.add("macOS would not hand over the fans; they stay on Auto", why: "On M3 and M4 chips the fans have to be released by macOS first. It normally takes a few seconds. Choose Auto and try again; if it repeats, a macOS update has probably changed something.", warn: true)
                    self.cfg.set = self.cfg.set.map { var x = $0; x.mode = .auto; return x }
                } else if note == "hot" { self.add("A sensor is at 100\u{00B0}: the fans run at full speed", why: "The fan helper checks the temperatures by itself, whatever the curve says.", warn: true) }
            }
        }
    }
    func setMode(_ i: Int, _ m: FanMode) {
        var c = cfg
        c.set[i].mode = m
        cfg = c
        if m == .curve { edit = c.set[i].curve }
        let who = c.linked ? "Fans" : "Fan \(i + 1)"
        add("\(who): \(m == .auto ? "back to macOS" : m == .curve ? "on the curve \(c.curve(c.set[i].curve).name)" : m == .fixed ? "fixed at \(Int(c.set[i].pct))%" : "full speed")")
    }
    func change(_ id: UUID, _ f: (inout Curve) -> Void) {                   // a built-in curve stays as it is: the change goes to a copy
        var c = cfg
        if let k = c.custom.firstIndex(where: { $0.id == id }) { f(&c.custom[k]); c.custom[k].tidy(); cfg = c; return }
        guard var b = builtins.first(where: { $0.id == id }) else { return }
        b.id = UUID(); b.builtin = false
        b.name = freeName("My \(b.name.lowercased())")
        f(&b); b.tidy()
        c.custom.append(b)
        for i in c.set.indices where c.set[i].curve == id && (i == 0 || !c.linked) { c.set[i].curve = b.id }
        cfg = c
        edit = b.id
    }
    func freeName(_ n: String) -> String {
        var k = 1, s = n
        while cfg.curves.contains(where: { $0.name == s }) { k += 1; s = "\(n) \(k)" }
        return s
    }
    func newCurve() {
        var b = cfg.curve(edit ?? builtins[1].id)
        b.id = UUID(); b.builtin = false; b.name = freeName("Custom")
        cfg.custom.append(b)
        edit = b.id
    }
    func deleteCurve(_ id: UUID) {
        var c = cfg
        c.custom.removeAll { $0.id == id }
        for i in c.set.indices where c.set[i].curve == id { c.set[i].curve = builtins[1].id }
        cfg = c
        edit = c.set[0].curve
    }
    // the helper: copied to where only an administrator can change it, and started by macOS
    func helperInstall(_ on: Bool) {
        func sh(_ s: String) -> String { "'" + s.replacingOccurrences(of: "'", with: "'\\''") + "'" }
        let src = Bundle.main.bundlePath + "/Contents/MacOS/flux-fand"
        let dst = "/Library/PrivilegedHelperTools/com.flux.fand", pl = "/Library/LaunchDaemons/com.flux.fand.plist"
        let plist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\"><plist version=\"1.0\"><dict><key>Label</key><string>com.flux.fand</string><key>ProgramArguments</key><array><string>\(dst)</string></array><key>RunAtLoad</key><true/><key>KeepAlive</key><true/><key>ThrottleInterval</key><integer>10</integer></dict></plist>"
        let off = "/bin/launchctl bootout system/com.flux.fand 2>/dev/null; "
        let cmd = on ? off + "/bin/sleep 1; /bin/mkdir -p /Library/PrivilegedHelperTools && /bin/rm -f \(dst) && /bin/cp \(sh(src)) \(dst) && /usr/sbin/chown root:wheel \(dst) && /bin/chmod 755 \(dst) && /usr/bin/xattr -c \(dst) && /usr/bin/printf %s \(sh(plist)) > \(pl) && /usr/sbin/chown root:wheel \(pl) && /bin/chmod 644 \(pl) && /bin/launchctl bootstrap system \(pl)"
                     : off + "/bin/sleep 1; /bin/rm -f \(dst) \(pl)"
        let lit = cmd.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"")
        var err: NSDictionary?
        NSAppleScript(source: "do shell script \"\(lit)\" with prompt \"Flux needs your password once to \(on ? "install" : "remove") its fan helper.\" with administrator privileges")?.executeAndReturnError(&err)
        if let e = err {
            if (e[NSAppleScript.errorNumber] as? Int) != -128 { add("The fan helper could not be \(on ? "installed" : "removed")", why: e[NSAppleScript.errorMessage] as? String ?? "", warn: true) }
        } else {
            add(on ? "Fan helper installed" : "Fan helper removed; macOS runs the fans", why: on ? "Only an administrator may set a fan on a Mac. This small helper does that and nothing else, and gives the fans back if Flux goes silent for 10 seconds." : "")
            if !on { helper = 0; cfg.set = cfg.set.map { var x = $0; x.mode = .auto; return x } }
        }
    }

    // MARK: apps
    private func appsRead() {
        var a = [ProcS](repeating: ProcS(), count: 4096)
        let n = Int(hw_procs(&a, 4096)), now = Date(), dt = now.timeIntervalSince(wasAt)
        lastApps = now
        guard dt > 0.5 else { return }
        var by: [Int32: AppUse] = [:], seen: [Int32: (UInt64, UInt64)] = [:]
        for p in a.prefix(n) {
            seen[p.pid] = (p.cpu_ns, p.energy_nj)
            var u = by[p.resp] ?? AppUse(id: Int(p.resp))
            u.mem += Double(p.mem) / 1_073_741_824; u.procs += 1
            if let w = was[p.pid], p.cpu_ns >= w.0, p.energy_nj >= w.1 {
                u.cpu += Double(p.cpu_ns - w.0) / 1e9 / dt * 100
                u.watts += Double(p.energy_nj - w.1) / 1e9 / dt
            }
            if p.pid == p.resp || u.name.isEmpty { u.name = withUnsafeBytes(of: p.name) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) } }
            by[p.resp] = u
        }
        let first = was.isEmpty
        was = seen; wasAt = now
        if first { return }
        let top = by.values.sorted { ($0.watts, $0.cpu, $0.mem) > ($1.watts, $1.cpu, $1.mem) }
        let big = Set(top.prefix(14).map(\.id) + by.values.sorted { $0.mem > $1.mem }.prefix(14).map(\.id))
        DispatchQueue.main.async {
            self.apps = top.filter { big.contains($0.id) || NSRunningApplication(processIdentifier: Int32($0.id))?.activationPolicy == .regular }.map { x in
                var u = x
                if let r = NSRunningApplication(processIdentifier: Int32(x.id)) {
                    u.name = r.localizedName ?? u.name; u.icon = r.icon; u.regular = r.activationPolicy == .regular
                }
                return u
            }
            self.runaway()
        }
    }
    private var busyFor: [Int: Date] = [:]
    private func runaway() {
        let front = NSWorkspace.shared.frontmostApplication?.processIdentifier ?? 0
        for a in apps where a.id != Int(front) && a.cpu > 90 {
            if busyFor[a.id] == nil { busyFor[a.id] = Date() }
            else if Date().timeIntervalSince(busyFor[a.id]!) > 900, told.insert("run\(a.id)").inserted {
                tell("\(a.name) has been busy for 15 minutes", String(format: "It uses %.0f%% of a core in the background%@.", a.cpu, a.watts > 0.5 ? String(format: " (about %.1f W)", a.watts) : ""),
                     why: "Fine if you left a build or an export running. Otherwise it has probably hung: Apps shows it, and can quit it.")
            }
        }
        let hot = Set(apps.filter { $0.cpu > 90 }.map(\.id))
        busyFor = busyFor.filter { hot.contains($0.key) }
    }

    // MARK: keep awake
    func awake(_ on: Bool, _ minutes: Int = 0, pid: Int32 = 0, name: String = "") {
        if idS != 0 { IOPMAssertionRelease(idS); idS = 0 }
        if idD != 0 { IOPMAssertionRelease(idD); idD = 0 }
        if on {
            let why = "Flux keeps this Mac awake" as CFString
            IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleSystemSleep as CFString, IOPMAssertionLevel(kIOPMAssertionLevelOn), why, &idS)
            if awakeScreen { IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleDisplaySleep as CFString, IOPMAssertionLevel(kIOPMAssertionLevelOn), why, &idD) }
        }
        awakeOn = on && (idS != 0 || demo)
        awakeUntil = on && minutes > 0 ? Date().addingTimeInterval(Double(minutes) * 60) : nil
        awakePid = on ? pid : 0; awakeName = on ? name : ""
    }
    private func awakeTick() {
        guard awakeOn else { return }
        if let u = awakeUntil, Date() > u { awake(false); add("Keep awake: time is up, the Mac may sleep again") }
        else if awakePid != 0, kill(awakePid, 0) != 0, errno == ESRCH { let n = awakeName; awake(false); add("Keep awake: \(n) has finished, the Mac may sleep again") }
        else if s.bat.ok, !s.bat.plugged, s.bat.pct <= 15 { awake(false); add("Keep awake: switched off at 15% battery", warn: true) }
    }
    // jobs one waits for: command-line tools that are running now
    func jobs() -> [(Int32, String)] {
        let want: Set<String> = ["claude", "codex", "node", "python3", "Python", "npm", "pnpm", "bun", "deno", "cargo", "rustc", "swift", "xcodebuild", "make", "ffmpeg", "rsync", "git", "docker", "ollama", "curl"]
        var a = [ProcS](repeating: ProcS(), count: 4096)
        let n = Int(hw_procs(&a, 4096))
        return a.prefix(n).compactMap { p in
            let s = withUnsafeBytes(of: p.name) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
            return want.contains(s) ? (p.pid, s) : nil
        }
    }

    // MARK: watching
    func tell(_ title: String, _ text: String, why: String = "") {
        add("\(title). \(text)", why: why, warn: true)
        guard alerts, !demo else { return }
        let c = UNMutableNotificationContent()
        c.title = title; c.body = text; c.sound = .default
        UNUserNotificationCenter.current().add(UNNotificationRequest(identifier: UUID().uuidString, content: c, trigger: nil))
    }
    private func lasting(_ key: String, _ on: Bool, _ secs: Double) -> Bool {     // true once, when it has been so for that long
        if !on { bad[key] = nil; if bad[key + "ok"] == nil { bad[key + "ok"] = Date() }
            if let t = bad[key + "ok"], Date().timeIntervalSince(t) > 600 { told.remove(key) }
            return false }
        bad[key + "ok"] = nil
        if bad[key] == nil { bad[key] = Date() }
        return Date().timeIntervalSince(bad[key]!) >= secs && told.insert(key).inserted
    }
    private func watch() {
        let b = s.bat
        if lasting("hot", s.t(.cpu) >= 97, 120) { tell("The chip is very hot", String(format: "CPU average %.0f\u{00B0} for two minutes.", s.t(.cpu)), why: "At this point the chip slows itself down. A blocked vent, a blanket under it, or a very heavy job. The Cool curve on Fans brings it down.") }
        if lasting("stopfan", s.t(.cpu) >= 90 && !s.fans.isEmpty && s.fans.contains { $0.rpm < 200 }, 60) { tell("A fan does not turn", String(format: "The chip is at %.0f\u{00B0} and a fan reports 0 rpm.", s.t(.cpu)), why: "At this heat macOS always runs the fans. If it stays so, have the fan looked at.") }
        if lasting("mem", s.mem.level >= 4, 60) { tell("Memory is full", String(format: "%.1f GB in swap.", s.mem.swap), why: "The Mac is moving memory to the SSD and gets slow. Apps shows who uses the most.") }
        if lasting("drain", b.ok && b.plugged && b.watts < -3 && b.pct < 95, 300) { tell("Plugged in, but the battery is draining", String(format: "The charger gives %.0f W and the Mac needs more.", b.inWatts.isFinite ? b.inWatts : Double(b.adapterW)), why: "A charger or cable that is too weak for this load. The 14-inch M4 Pro comes with 70 or 96 W.") }
        if lasting("bhot", b.ok && b.temp >= 42, 300) { tell("The battery is warm", String(format: "%.0f\u{00B0} for five minutes.", b.temp), why: "Heat ages a battery faster than anything else. Unplug it, or let it stand free.") }
    }
    private func slow(_ n: Snap) {                                          // every 15 minutes: the drive, the free space, once a day the battery's history
        var x = SsdS()
        hw_ssd(&x)
        var fr = 0.0, tot = 0.0
        if let v = try? URL(fileURLWithPath: "/").resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey, .volumeTotalCapacityKey]) {
            fr = Double(v.volumeAvailableCapacityForImportantUsage ?? 0) / 1e9; tot = Double(v.volumeTotalCapacity ?? 0) / 1e9
        }
        let day = String(stamp.string(from: Date()).prefix(10)), f = dir.appendingPathComponent("history.csv")
        var old = (try? String(contentsOf: f, encoding: .utf8)) ?? "date,battery_health_pct,battery_full_mAh,cycles,ssd_used_pct,ssd_written_TB,ssd_media_errors\n"
        if n.bat.ok, !old.contains("\n" + day), !demo {
            old += String(format: "%@,%.1f,%d,%d,%d,%.2f,%llu\n", day, n.bat.health, n.bat.fullNow, n.bat.cycles, x.used, x.writtenTB, x.media)
            try? old.write(to: f, atomically: true, encoding: .utf8)
        }
        DispatchQueue.main.async {
            let was = UserDefaults.standard.integer(forKey: "media")
            if x.ok != 0, Int(x.media) > was { self.tell("The SSD reports errors", "\(x.media) read errors in its own log.", why: "New ones are the clearest sign of a failing drive: back up now with Time Machine, then have it checked."); UserDefaults.standard.set(Int(x.media), forKey: "media") }
            if x.ok != 0, x.crit != 0, self.told.insert("crit").inserted { self.tell("The SSD reports a fault", "Its own critical-warning flag is set.", why: "Back up before anything else.") }
            self.ssd = x; self.disk = (fr, tot)
        }
    }
    func health() -> [Health] {
        var o: [Health] = []
        let b = s.bat, T = s.t(.cpu)
        o.append(Health(id: "Battery", state: !b.ok ? 0 : b.health < 80 ? 2 : 1, text: !b.ok ? "No battery" : String(format: "%.0f%% of its first capacity, %d cycles", b.health, b.cycles)))
        o.append(Health(id: "Drive", state: ssd.ok == 0 ? 0 : ssd.crit != 0 || ssd.media > 0 ? 3 : ssd.used > 80 ? 2 : 1,
                        text: ssd.ok == 0 ? "The drive gave no reading" : String(format: "%d%% of its life used, %.1f TB written, %llu errors", ssd.used, ssd.writtenTB, ssd.media)))
        o.append(Health(id: "Free space", state: disk.total == 0 ? 0 : disk.free / disk.total < 0.1 ? 2 : 1, text: disk.total == 0 ? "Reading" : String(format: "%.0f of %.0f GB free", disk.free, disk.total)))
        o.append(Health(id: "Heat", state: T.isNaN ? 0 : T >= 97 ? 3 : 1, text: T.isNaN ? "No sensor found" : String(format: "CPU %.0f\u{00B0}, GPU %.0f\u{00B0}", T, s.t(.gpu))))
        let still = T >= 90 && s.fans.contains { $0.rpm < 200 }
        o.append(Health(id: "Fans", state: s.fans.isEmpty ? 0 : still ? 3 : 1, text: s.fans.isEmpty ? "None found" : s.fans.allSatisfy { $0.rpm < 200 } ? "Off: the Mac is cool enough" : s.fans.map { "\(Int($0.rpm)) rpm" }.joined(separator: ", ")))
        o.append(Health(id: "Memory", state: s.mem.level >= 4 ? 3 : s.mem.level == 2 ? 2 : 1, text: String(format: "%.0f of %.0f GB, %.1f GB swap", s.mem.used, s.mem.total, s.mem.swap)))
        return o
    }

    private func readInfo() {
        var i = Info()
        i.chip = sysctlStr("machdep.cpu.brand_string"); i.model = sysctlStr("hw.model")
        let e = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOPlatformExpertDevice"))
        if e != 0 {
            i.serial = IORegistryEntryCreateCFProperty(e, kIOPlatformSerialNumberKey as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? String ?? ""
            IOObjectRelease(e)
        }
        i.os = ProcessInfo.processInfo.operatingSystemVersionString
        i.ram = "\(ProcessInfo.processInfo.physicalMemory / 1_073_741_824) GB"
        i.cores = "\(ProcessInfo.processInfo.processorCount)"
        DispatchQueue.main.async { self.info = i; self.objectWillChange.send() }
    }

    // MARK: report and diagnostics
    func report() {
        let b = s.bat, gr = Locale.preferredLanguages.first?.hasPrefix("el") == true || Locale.current.region?.identifier == "GR"
        func t(_ e: String, _ g: String) -> String { gr ? g : e }
        func x(_ s: String) -> String { s.replacingOccurrences(of: "&", with: "&amp;").replacingOccurrences(of: "<", with: "&lt;").replacingOccurrences(of: ">", with: "&gt;") }
        func row(_ k: String, _ v: String) -> String { v.isEmpty ? "" : "<tr><th>\(x(k))</th><td>\(x(v))</td></tr>" }
        var h = "<!DOCTYPE html><html><head><meta charset=utf-8><title>Flux</title><style>body{font:15px/1.5 -apple-system,sans-serif;max-width:860px;margin:32px auto;padding:0 20px;color:#111;background:#fff}h1{margin:0 0 4px}h2{font-size:18px;margin:30px 0 8px;border-bottom:2px solid #111;padding-bottom:4px}table{border-collapse:collapse;width:100%}th,td{text-align:left;vertical-align:top;padding:6px 10px 6px 0;border-bottom:1px solid #ddd}tr>th:first-child{width:220px}.s{color:#555;font-size:13px}</style></head><body>"
        h += "<h1>\(t("Hardware report", "Αναφορά υλικού"))</h1><p class=s>\(stamp.string(from: Date())), Flux \(FLUX_VERSION)</p>"
        h += "<h2>\(t("The Mac", "Ο υπολογιστής"))</h2><table>" + row(t("Model", "Μοντέλο"), info.model) + row(t("Chip", "Τσιπ"), info.chip) + row(t("Memory", "Μνήμη"), info.ram) + row(t("Serial number", "Σειριακός αριθμός"), info.serial) + row("macOS", info.os) + "</table>"
        h += "<h2>\(t("Battery", "Μπαταρία"))</h2><table>" + row(t("Capacity", "Χωρητικότητα"), String(format: "%.1f%% (%d / %d mAh)", b.health, b.fullNow, b.design)) + row(t("Cycles", "Κύκλοι"), "\(b.cycles)") + row(t("Temperature", "Θερμοκρασία"), b.temp.isFinite ? String(format: "%.1f \u{00B0}C", b.temp) : "") + row(t("Serial number", "Σειριακός αριθμός"), b.serial) + "</table>"
        if ssd.ok != 0 { h += "<h2>SSD</h2><table>" + row(t("Life used", "Φθορά"), "\(ssd.used)%") + row(t("Spare", "Εφεδρικά"), "\(ssd.spare)%") + row(t("Written", "Εγγραφές"), String(format: "%.1f TB", ssd.writtenTB)) + row(t("Read errors", "Σφάλματα ανάγνωσης"), "\(ssd.media)") + row(t("Hours", "Ώρες λειτουργίας"), "\(ssd.hours)") + "</table>" }
        let hist = ((try? String(contentsOf: dir.appendingPathComponent("history.csv"), encoding: .utf8)) ?? "").split(separator: "\n").dropFirst().suffix(120).reversed()
        if !hist.isEmpty {
            h += "<h2>\(t("Over time", "Στον χρόνο"))</h2><table><tr><th>\(t("Date", "Ημερομηνία"))</th><th>\(t("Battery", "Μπαταρία"))</th><th>\(t("Cycles", "Κύκλοι"))</th><th>SSD</th></tr>"
            for l in hist { let f = l.split(separator: ",", omittingEmptySubsequences: false).map(String.init); if f.count >= 6 { h += "<tr><th>\(x(f[0]))</th><td>\(x(f[1]))%</td><td>\(x(f[3]))</td><td>\(x(f[4]))% / \(x(f[5])) TB</td></tr>" } }
            h += "</table>"
        }
        let w = log.filter(\.warn)
        h += "<h2>\(t("Warnings since Flux started", "Προειδοποιήσεις από την εκκίνηση του Flux"))</h2>" + (w.isEmpty ? "<p>\(t("None.", "Καμία."))</p>" : "<table>" + w.map { row(stamp.string(from: $0.at), $0.text) }.joined() + "</table>") + "</body></html>"
        let d = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
        let u = d.appendingPathComponent("Flux report \(String(stamp.string(from: Date()).prefix(16)).replacingOccurrences(of: ":", with: "")).html")
        do { try h.write(to: u, atomically: true, encoding: .utf8); NSWorkspace.shared.open(u); add("Report saved in Documents: \(u.lastPathComponent)") }
        catch { add("The report could not be written", why: error.localizedDescription, warn: true) }
    }
    func diagnostics() {
        q.async {
            var o = "Flux \(FLUX_VERSION)  \(self.info.model)  \(self.info.chip)  \(self.info.os)\nhelper \(self.helper) \(self.fanNote)\n"
            for f in self.rd.fans() { o += "fan \(f.id): \(Int(f.rpm)) rpm, target \(Int(f.target)), \(Int(f.min))-\(Int(f.max)), Md \(smc_num("F\(f.id)Md")) md \(smc_num("F\(f.id)md"))\n" }
            o += "Ftst \(smc_num("Ftst"))  PSTR \(smc_num("PSTR"))  PDTR \(smc_num("PDTR"))  PPBR \(smc_num("PPBR"))\n"
            let b = self.rd.battery()
            o += String(format: "battery %d%% %.2f W, in %.2f W, adapter %d W %@, %d/%d mAh, %d cycles, %.1f C\n", b.pct, b.watts, b.inWatts, b.adapterW, b.adapterName, b.fullNow, b.design, b.cycles, b.temp)
            o += "ssd ok \(self.ssd.ok) used \(self.ssd.used)\n" + self.rd.allT.map { String(format: "%@ %.1f", $0, smc_num($0)) }.joined(separator: "  ")
            DispatchQueue.main.async { NSPasteboard.general.clearContents(); NSPasteboard.general.setString(o, forType: .string); self.add("Diagnostics copied") }
        }
    }
}
let stamp: DateFormatter = { let f = DateFormatter(); f.locale = Locale(identifier: "en_US_POSIX"); f.dateFormat = "yyyy-MM-dd HH:mm:ss"; return f }()

// MARK: updates, signed with the same key as Flux for Windows (the private half is not on GitHub)
enum Updater {
    static let key: [UInt8] = [0x49, 0x6d, 0x38, 0x1c, 0x7f, 0xf8, 0x72, 0x15, 0x86, 0xe3, 0xdb, 0x52, 0xe8, 0x99, 0xb5, 0x86, 0xea, 0x04, 0x29, 0xd1, 0xb5, 0x97, 0x08, 0x00, 0x99, 0xfa, 0x5b, 0x5b, 0x98, 0xcc, 0xad, 0x7d, 0xe2, 0x23, 0x35, 0x96, 0x20, 0xc3, 0xd1, 0x33, 0x28, 0x9a, 0x5c, 0x58, 0xa5, 0x90, 0xab, 0x29, 0x26, 0xbf, 0x71, 0xa1, 0xea, 0x7c, 0x55, 0x8d, 0x6e, 0xa3, 0x00, 0xac, 0xe3, 0x9d, 0x3b, 0xce]
    static let repos = ["flux-updates", "Panel"]
    static func get(_ file: String, _ done: @escaping (Data?) -> Void) {
        func go(_ i: Int) {
            guard i < repos.count * 2 else { done(nil); return }
            let api = i % 2 == 0, r = repos[i / 2]
            var q = URLRequest(url: URL(string: api ? "https://api.github.com/repos/tzortzistzo/\(r)/contents/mac/\(file)?ref=main" : "https://raw.githubusercontent.com/tzortzistzo/\(r)/main/mac/\(file)")!, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 60)
            if api { q.setValue("application/vnd.github.raw", forHTTPHeaderField: "Accept") }
            URLSession.shared.dataTask(with: q) { d, p, _ in
                if let d, !d.isEmpty, (p as? HTTPURLResponse)?.statusCode == 200 { done(d) } else { go(i + 1) }
            }.resume()
        }
        go(0)
    }
    static func num(_ v: String) -> Int { let p = v.split(separator: ".").map { Int($0) ?? -1 }; return p.count == 3 && p.allSatisfy { $0 >= 0 && $0 < 1000 } ? p[0] * 1_000_000 + p[1] * 1000 + p[2] : 0 }
    struct Offer { var ver, sha: String, size: Int }
    static func parse(_ d: Data) -> Offer? {                               // version, sha256, size, signature
        let f = String(decoding: d, as: UTF8.self).split(whereSeparator: \.isWhitespace).map(String.init)
        guard f.count >= 4, num(f[0]) > 0, f[1].count == 64, let n = Int(f[2]), n > 0, n < 64 << 20, f[3].count == 128 else { return nil }
        var sig = [UInt8](), i = f[3].startIndex
        while i < f[3].endIndex { let j = f[3].index(i, offsetBy: 2); guard let b = UInt8(f[3][i..<j], radix: 16) else { return nil }; sig.append(b); i = j }
        guard let k = try? P256.Signing.PublicKey(rawRepresentation: key), let s = try? P256.Signing.ECDSASignature(rawRepresentation: sig),
              k.isValidSignature(s, for: Data("FluxMac \(f[0]) \(f[1]) \(n)".utf8)) else { return nil }
        return Offer(ver: f[0], sha: f[1], size: n)
    }
    static func check(manual: Bool, install: Bool = false) {
        let m = Model.shared
        func say(_ s: String) { DispatchQueue.main.async { m.upd = s } }
        if manual { say("Checking\u{2026}") }
        get("version.txt") { d in
            guard let d else { if manual { say("No connection") }; return }
            guard let o = parse(d) else { if manual { say("The update is not signed by Flux's key: refused") }; return }
            guard num(o.ver) > num(FLUX_VERSION) else { say(manual ? "Up to date" : ""); DispatchQueue.main.async { m.updVer = "" }; return }
            DispatchQueue.main.async { m.updVer = o.ver }
            guard install else { say("Version \(o.ver) is ready"); return }
            say("Downloading \(o.ver)\u{2026}")
            get("releases/Flux-mac-\(o.ver).zip") { z in
                guard let z, z.count == o.size, SHA256.hash(data: z).map({ String(format: "%02x", $0) }).joined() == o.sha else { say("The download is not the signed file: not installed"); return }
                let fm = FileManager.default, t = fm.temporaryDirectory.appendingPathComponent("flux-\(UUID().uuidString)")
                let me = Bundle.main.bundleURL, app = t.appendingPathComponent("Flux.app"), old = t.appendingPathComponent("old.app")
                do {
                    try fm.createDirectory(at: t, withIntermediateDirectories: true)
                    let zip = t.appendingPathComponent("f.zip")
                    try z.write(to: zip)
                    guard run("/usr/bin/ditto", ["-x", "-k", zip.path, t.path]).0 == 0, fm.fileExists(atPath: app.path) else { say("Could not unpack the update"); return }
                    try fm.moveItem(at: me, to: old)
                    do { try fm.moveItem(at: app, to: me) } catch { try? fm.moveItem(at: old, to: me); throw error }
                    DispatchQueue.main.async { relaunch(me) }
                } catch { say("Not installed: \(error.localizedDescription)") }
            }
        }
    }
    static func relaunch(_ u: URL) {
        Model.shared.quit()
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/bin/sh")
        p.arguments = ["-c", "while /bin/kill -0 \"$1\" 2>/dev/null; do /bin/sleep 0.2; done; /usr/bin/open \"$2\"", "sh", "\(ProcessInfo.processInfo.processIdentifier)", u.path]
        try? p.run()
        NSApp.terminate(nil)
    }
}
