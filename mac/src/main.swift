// main.swift: the menu-bar item, the window, and the demo pictures the build makes to look at the pages.
import AppKit
import ServiceManagement
import SwiftUI
import UserNotifications

func SMAppServiceOn() -> Bool { SMAppService.mainApp.status == .enabled }
func loginSet(_ on: Bool) throws { if on { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() } }

final class App: NSObject, NSApplicationDelegate, NSWindowDelegate, NSPopoverDelegate {
    var item: NSStatusItem!, pop = NSPopover(), win: NSWindow?
    let m = Model.shared
    func applicationDidFinishLaunching(_ n: Notification) {
        let others = NSRunningApplication.runningApplications(withBundleIdentifier: Bundle.main.bundleIdentifier ?? "com.flux.mac").filter { $0 != .current }
        if let o = others.first { o.activate(); NSApp.terminate(nil); return }
        if moveToApplications() { return }
        menu()
        item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        item.button?.target = self; item.button?.action = #selector(toggle)
        item.button?.imagePosition = .imageLeading
        let i = NSImage(systemSymbolName: "bolt.horizontal", accessibilityDescription: "Flux")
        i?.isTemplate = true
        item.button?.image = i
        pop.behavior = .transient; pop.delegate = self
        pop.appearance = NSAppearance(named: .darkAqua)
        m.onTick = { [weak self] in self?.title() }
        m.start()
        if m.alerts { UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in } }
        Timer.scheduledTimer(withTimeInterval: 6 * 3600, repeats: true) { _ in if Model.shared.autoCheck { Updater.check(manual: false) } }
        DispatchQueue.main.asyncAfter(deadline: .now() + 60) { if Model.shared.autoCheck { Updater.check(manual: false) } }
        if !UserDefaults.standard.bool(forKey: "seen") { UserDefaults.standard.set(true, forKey: "seen"); show() }
    }
    func applicationWillTerminate(_ n: Notification) { m.quit() }
    func applicationShouldHandleReopen(_ s: NSApplication, hasVisibleWindows: Bool) -> Bool { show(); return true }
    func title() {
        let s = m.s
        var a: [String] = []
        if m.mbTemp { a.append(f0(s.t(.cpu), "\u{00B0}")) }
        if m.mbWatt { a.append(f0(s.sysW, " W")) }
        if m.mbFan, let r = s.fans.map(\.rpm).max() { a.append(rpm(r)) }
        if m.mbBat, s.bat.ok { a.append((s.bat.watts > 0.05 ? "+" : "") + f0(s.bat.watts, " W")) }
        item?.button?.attributedTitle = NSAttributedString(string: a.isEmpty ? "" : " " + a.joined(separator: "  "), attributes: [.font: NSFont.monospacedDigitSystemFont(ofSize: 12, weight: .medium)])
    }
    @objc func toggle() {
        if pop.isShown { pop.performClose(nil); return }
        guard let b = item.button else { return }
        m.visible = true
        let h = NSHostingController(rootView: Panel(open: { [weak self] in self?.pop.performClose(nil); self?.show() }))
        h.sizingOptions = .preferredContentSize
        pop.contentViewController = h
        pop.show(relativeTo: b.bounds, of: b, preferredEdge: .minY)
        pop.contentViewController?.view.window?.makeKey()
    }
    func popoverDidClose(_ n: Notification) { pop.contentViewController = nil; m.visible = win?.isVisible ?? false }
    @objc func show() {
        if win == nil {
            let w = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 920, height: 700), styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView], backing: .buffered, defer: false)
            w.titlebarAppearsTransparent = true; w.titleVisibility = .hidden; w.title = "Flux"
            w.backgroundColor = NSColor(white: 0.043, alpha: 1); w.appearance = NSAppearance(named: .darkAqua)
            w.isReleasedWhenClosed = false; w.delegate = self; w.contentMinSize = NSSize(width: 860, height: 620)
            w.contentView = NSHostingView(rootView: Main())
            w.center(); w.setFrameAutosaveName("main")
            win = w
        }
        m.visible = true
        NSApp.setActivationPolicy(.regular)
        win?.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }
    func windowWillClose(_ n: Notification) { m.visible = false; win?.contentView = nil; win = nil; NSApp.setActivationPolicy(.accessory) }
    func menu() {
        let a = NSMenu(), i = NSMenuItem(), s = NSMenu(), e = NSMenuItem(), es = NSMenu(title: "Edit")
        s.addItem(withTitle: "Close window", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        s.addItem(.separator())
        s.addItem(withTitle: "Quit Flux", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        es.addItem(withTitle: "Cut", action: #selector(NSText.cut(_:)), keyEquivalent: "x"); es.addItem(withTitle: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        es.addItem(withTitle: "Paste", action: #selector(NSText.paste(_:)), keyEquivalent: "v"); es.addItem(withTitle: "Select All", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        i.submenu = s; e.submenu = es; a.addItem(i); a.addItem(e); NSApp.mainMenu = a
    }
    // run from Downloads: updates and the start at login need a fixed place
    func moveToApplications() -> Bool {
        let me = Bundle.main.bundleURL, to = URL(fileURLWithPath: "/Applications/Flux.app")
        guard me.pathExtension == "app", !me.path.hasPrefix("/Applications/"), !me.path.hasPrefix(NSHomeDirectory() + "/Applications/") else { return false }
        NSApp.setActivationPolicy(.regular); NSApp.activate(ignoringOtherApps: true)
        let a = NSAlert()
        a.messageText = "Move Flux to Applications?"; a.informativeText = "It needs a fixed place to start with the Mac and to update itself."
        a.addButton(withTitle: "Move"); a.addButton(withTitle: "Not now")
        defer { NSApp.setActivationPolicy(.accessory) }
        guard a.runModal() == .alertFirstButtonReturn else { return false }
        let fm = FileManager.default
        do {
            if fm.fileExists(atPath: to.path) { try fm.trashItem(at: to, resultingItemURL: nil) }
            guard run("/usr/bin/ditto", ["--noqtn", me.path, to.path]).0 == 0 else { throw CocoaError(.fileWriteUnknown) }
            Updater.relaunch(to)
            return true
        } catch { let b = NSAlert(); b.messageText = "Flux could not be moved"; b.informativeText = "Drag it into Applications yourself. \(error.localizedDescription)"; b.runModal(); return false }
    }
}

// Flux --shots <folder>: every page with made-up figures, as pictures (the build looks at them; nothing is read or changed)
func shots(_ d: String) {
    let m = Model.shared
    m.demo = true
    m.info = Info(model: "Mac16,8", chip: "Apple M4 Pro", serial: "DEMO", os: "Version 26.2", ram: "24 GB", cores: "12")
    var s = Snap()
    s.temps = [.chip: 61, .cpu: 61, .cpuMax: 68, .gpu: 52, .battery: 31, .ssd: 40]
    s.cores = [0.7, 0.5, 0.4, 0.35, 0.82, 0.61, 0.2, 0.12, 0.3, 0.05, 0.02, 0.4]; s.cpu = 0.37; s.gpu = 22; s.sysW = 21.4
    s.fans = [Fan(id: 0, rpm: 2510, target: 2500, min: 2317, max: 6550, state: 2), Fan(id: 1, rpm: 2690, target: 2700, min: 2317, max: 7000, state: 2)]
    s.mem = Mem(used: 15.2, app: 9, wired: 3, comp: 3.2, cached: 5, total: 24, swap: 1.4, level: 1)
    var b = Battery(); b.ok = true; b.pct = 64; b.charging = true; b.plugged = true; b.watts = 41.6; b.inWatts = 66.2; b.adapterW = 70; b.adapterName = "70W USB-C Power Adapter"
    b.volts = 12.52; b.amps = 3.32; b.adapterV = 20; b.adapterA = 3.5; b.design = 6249; b.fullNow = 6104; b.cycles = 112; b.temp = 31.2; b.minutes = 48
    s.bat = b; m.s = s
    m.hist = (0..<360).map { i in let x = Double(i) / 30; return (Date(), 55 + 9 * sin(x) + 5 * sin(x * 3.1), 18 + 7 * sin(x) + 3 * sin(x * 4), 2500) }
    m.apps = [("Google Chrome", 4.8, 61.0, 3.9, 24), ("Claude", 1.9, 22, 1.1, 6), ("Cursor", 3.1, 97, 2.6, 13), ("Music", 0.4, 4, 0.3, 2), ("Finder", 0.05, 0.6, 0.2, 1)].enumerated().map { AppUse(id: 90000 + $0.offset, name: $0.element.0, icon: nil, cpu: $0.element.2, watts: $0.element.1, mem: $0.element.3, procs: $0.element.4, regular: true) }
    m.helper = 1; m.ssd.ok = 1; m.ssd.used = 2; m.ssd.spare = 100; m.ssd.writtenTB = 14.2; m.disk = (312, 494)
    var c = builtins[1]; c.id = UUID(); c.builtin = false; c.name = "Evening"; c.pts = pts([(50, 0), (60, 15), (70, 30), (80, 55), (90, 100)])
    m.cfg.custom = [c]; m.cfg.set[0] = FanSet(mode: .curve, curve: c.id); m.edit = c.id
    m.log = [LogLine(at: Date(), warn: true, text: "Plugged in, but the battery is draining. The charger gives 30 W and the Mac needs more.", why: "A charger or cable that is too weak for this load."), LogLine(at: Date(), warn: false, text: "Fans: on the curve Evening", why: ""), LogLine(at: Date(), warn: false, text: "Flux started", why: "")]
    func snap(_ v: some View, _ w: CGFloat, _ h: CGFloat?, _ n: String) {
        let k = NSHostingView(rootView: v)
        k.appearance = NSAppearance(named: .darkAqua)
        let z = NSSize(width: w, height: h ?? k.fittingSize.height)
        let win = NSWindow(contentRect: NSRect(origin: .zero, size: z), styleMask: [.borderless], backing: .buffered, defer: false)
        win.contentView = k; k.frame = NSRect(origin: .zero, size: z)
        win.orderFrontRegardless()
        RunLoop.main.run(until: Date().addingTimeInterval(0.6))
        guard let r = k.bitmapImageRepForCachingDisplay(in: k.bounds) else { return }
        k.cacheDisplay(in: k.bounds, to: r)
        try? r.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: "\(d)/\(n).png"))
        win.orderOut(nil)
    }
    for i in pages.indices { m.page = i; snap(Main(), 920, 700, "p\(i)") }
    snap(Panel(open: {}), 316, nil, "panel")
}
let app = NSApplication.shared
let a = CommandLine.arguments
if a.count > 2, a[1] == "--shots" { app.setActivationPolicy(.accessory); shots(a[2]); exit(0) }
if a.count > 1, a[1] == "--read" {                                         // the readings once, as text (the build runs it)
    let r = Reader(); print("temps", r.temps(), "fans", r.fans(), "bat", r.battery().ok, "gpu", r.gpu(), "mem", r.mem(), "cores", r.cores().count, "keys", r.allT.count)
    var p = [ProcS](repeating: ProcS(), count: 4096); print("procs", hw_procs(&p, 4096)); var x = SsdS(); hw_ssd(&x); print("ssd", x)
    exit(0)
}
if a.count > 1, a[1] == "--test" {                                         // the build fails when one of these does
    var n: Int32 = 0
    func ck(_ ok: Bool, _ t: String) { print(ok ? "ok  " : "BAD ", t); if !ok { n += 1 } }
    var f = Follow(); let q = builtins[1]
    ck(f.step(q, 40, 2) == nil, "cold: macOS has the fans")
    for _ in 0..<30 { _ = f.step(q, 85, 2) }
    ck(abs((f.step(q, 85, 2) ?? 0) - 72) < 1, "85 degrees: 72%")
    ck((f.step(q, 60, 2) ?? 0) > 60, "cooling: slows down gently")
    ck(f.step(q, .nan, 2) == nil, "no reading: macOS has the fans")
    var c = q; c.pts = pts([(80, 50), (40, 90), (200, -5)]); c.tidy()
    ck(c.pts.map(\.t) == [40, 80, 100] && c.pts.map(\.p) == [90, 90, 90], "a bad curve is put in order")
    let m = Model.shared; m.demo = true; m.change(q.id) { $0.pts[0].p = 5 }
    ck(m.cfg.custom.count == 1 && builtins[1].pts[0].p == 0 && m.cfg.set[0].curve == m.cfg.custom[0].id, "changing a ready-made curve makes a copy")
    ck((try? JSONDecoder().decode(FanCfg.self, from: JSONEncoder().encode(m.cfg))) == m.cfg, "settings are kept")
    if a.count > 2, let d = FileManager.default.contents(atPath: a[2]) { ck(Updater.parse(d)?.ver == "9.9.9", "a signed update is taken"); ck(Updater.parse(Data(String(decoding: d, as: UTF8.self).replacingOccurrences(of: "9.9.9", with: "9.9.8").utf8)) == nil, "a changed one is refused") }
    exit(n)
}
let del = App()
app.delegate = del
app.setActivationPolicy(.accessory)
app.run()
