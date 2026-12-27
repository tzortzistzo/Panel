// UI.swift: Flux's window and menu-bar panel, in the same Ink look as on Windows.
import SwiftUI

enum C {
    static let page = Color(hex: 0x0B0B0B), top = Color(hex: 0x1C1C1C), bot = Color(hex: 0x141414), line = Color(hex: 0x2A2A2A), cell = Color(hex: 0x222222)
    static let text = Color(hex: 0xEDEDED), sub = Color(hex: 0xA0A0A0), faint = Color(hex: 0x737373), ink = Color(hex: 0xD6D6D6)
    static let green = Color(hex: 0x34C759), amber = Color(hex: 0xF59E0B), red = Color(hex: 0xEF4444)
}
extension Color { init(hex: UInt32) { self.init(.sRGB, red: Double(hex >> 16 & 255) / 255, green: Double(hex >> 8 & 255) / 255, blue: Double(hex & 255) / 255) } }
func ui(_ s: CGFloat, _ w: Font.Weight = .medium) -> Font { .custom(w == .bold ? "Manrope-Bold" : w == .semibold ? "Manrope-SemiBold" : w == .regular ? "Manrope-Regular" : "Manrope-Medium", size: s) }
func mono(_ s: CGFloat, _ b: Bool = true) -> Font { .custom(b ? "JetBrainsMono-SemiBold" : "JetBrainsMono-Regular", size: s) }
func f0(_ v: Double, _ u: String = "") -> String { v.isFinite ? String(format: "%.0f", v) + u : "\u{2013}" }
func f1(_ v: Double, _ u: String = "") -> String { v.isFinite ? String(format: "%.1f", v) + u : "\u{2013}" }
func rpm(_ v: Double) -> String { v < 1 ? "off" : (Int(v)).formatted(.number.locale(Locale(identifier: "en_US"))) + " rpm" }
func hm(_ m: Int) -> String { m < 0 ? "\u{2013}" : m >= 60 ? "\(m / 60) h \(m % 60) min" : "\(m) min" }
func hue(_ t: Double, _ warm: Double = 85, _ hot: Double = 97) -> Color { !t.isFinite ? C.faint : t >= hot ? C.red : t >= warm ? C.amber : C.text }

struct Hatch: View {
    var body: some View {
        Canvas { g, z in
            var p = Path(), x = -z.height
            while x < z.width { p.move(to: CGPoint(x: x, y: z.height)); p.addLine(to: CGPoint(x: x + z.height, y: 0)); x += 10 }
            g.stroke(p, with: .color(.white.opacity(0.035)), lineWidth: 1)
        }.background(C.page)
    }
}
struct Corners: Shape {
    func path(in r: CGRect) -> Path {
        var p = Path(); let l: CGFloat = 8, o: CGFloat = 3
        let a = r.insetBy(dx: -o, dy: -o)
        for (x, y, sx, sy) in [(a.minX, a.minY, 1.0, 1.0), (a.maxX, a.minY, -1, 1), (a.minX, a.maxY, 1, -1), (a.maxX, a.maxY, -1, -1)] {
            p.move(to: CGPoint(x: x + l * sx, y: y)); p.addLine(to: CGPoint(x: x, y: y)); p.addLine(to: CGPoint(x: x, y: y + l * sy))
        }
        return p
    }
}
struct Card<V: View>: View {
    var title = "", sub = "", pad: CGFloat = 16
    @ViewBuilder var body_: V
    init(_ t: String = "", _ s: String = "", pad: CGFloat = 16, @ViewBuilder _ b: () -> V) { title = t; sub = s; self.pad = pad; body_ = b() }
    var body: some View {
        VStack(alignment: .leading, spacing: 9) {
            if !title.isEmpty { HStack(alignment: .firstTextBaseline, spacing: 8) { Text(title).font(ui(13, .semibold)).foregroundStyle(C.text); Text(sub).font(ui(11)).foregroundStyle(C.faint).lineLimit(1) }.padding(.leading, 2) }
            VStack(alignment: .leading, spacing: 0) { body_ }
                .padding(pad).frame(maxWidth: .infinity, alignment: .leading)
                .background(LinearGradient(colors: [C.top, C.bot], startPoint: .top, endPoint: .bottom))
                .overlay(Rectangle().stroke(C.line, lineWidth: 1))
                .overlay(Corners().stroke(C.faint.opacity(0.8), lineWidth: 1))
        }
    }
}
struct Rule: View { var body: some View { Rectangle().fill(C.line).frame(height: 1).padding(.vertical, 10) } }
struct Row<V: View>: View {
    var t: String, s: String
    var v: V
    init(_ t: String, _ s: String = "", @ViewBuilder _ v: () -> V) { self.t = t; self.s = s; self.v = v() }
    var body: some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 1) { Text(t).font(ui(12.5)).foregroundStyle(C.text); if !s.isEmpty { Text(s).font(ui(11)).foregroundStyle(C.faint).fixedSize(horizontal: false, vertical: true) } }
            Spacer(minLength: 8)
            v
        }
    }
}
func val(_ s: String, _ c: Color = C.text) -> some View { Text(s).font(mono(12.5)).foregroundStyle(c).lineLimit(1) }
struct Btn: ButtonStyle {
    var on = false
    func makeBody(configuration c: Configuration) -> some View {
        c.label.font(ui(12, .semibold)).foregroundStyle(on ? Color.black : C.text).lineLimit(1).fixedSize()
            .padding(.horizontal, 12).frame(height: 28)
            .background(on ? C.ink : c.isPressed ? C.line : C.cell).overlay(RoundedRectangle(cornerRadius: 3).stroke(C.line)).clipShape(RoundedRectangle(cornerRadius: 3)).contentShape(Rectangle())
    }
}
struct Seg<T: Hashable>: View {
    var items: [(T, String)]
    @Binding var sel: T
    var body: some View {
        HStack(spacing: 2) {
            ForEach(items, id: \.0) { i in
                Button { sel = i.0 } label: {
                    Text(i.1).font(ui(12, sel == i.0 ? .semibold : .medium)).foregroundStyle(sel == i.0 ? C.text : C.faint).lineLimit(1).fixedSize()
                        .padding(.horizontal, 11).frame(height: 24).background(sel == i.0 ? Color(hex: 0x4A4A4C) : .clear).clipShape(RoundedRectangle(cornerRadius: 3)).contentShape(Rectangle())
                }.buttonStyle(.plain)
            }
        }.padding(2).background(C.cell.opacity(0.7)).clipShape(RoundedRectangle(cornerRadius: 4))
    }
}
struct Tog: View {                                                        // OFF | ON
    @Binding var on: Bool
    var body: some View {
        Button { on.toggle() } label: {
            HStack(spacing: 0) {
                Text("OFF").frame(width: 34, height: 22).background(on ? .clear : Color(hex: 0x4A4A4C)).foregroundStyle(on ? C.faint : C.text)
                Text("ON").frame(width: 34, height: 22).background(on ? C.green : .clear).foregroundStyle(on ? Color.black : C.faint)
            }.font(ui(10.5, .bold)).overlay(RoundedRectangle(cornerRadius: 3).stroke(C.line)).clipShape(RoundedRectangle(cornerRadius: 3)).contentShape(Rectangle())
        }.buttonStyle(.plain).accessibilityValue(on ? "On" : "Off")
    }
}
struct Ticks: View {
    var pct: Double, n = 10, color = C.ink
    var body: some View { HStack(spacing: 2) { ForEach(0..<n, id: \.self) { i in Rectangle().fill(Double(i) < pct / 100 * Double(n) - 0.01 ? color : C.line).frame(height: 8) } } }
}
struct Big: View {
    var t: String, v: String, sub: String, pct: Double, c = C.text
    var body: some View {
        VStack(alignment: .leading, spacing: 7) {
            Text(t).font(ui(11.5)).foregroundStyle(C.sub)
            Text(v).font(mono(25)).foregroundStyle(c).lineLimit(1).minimumScaleFactor(0.6)
            Ticks(pct: pct, color: c == C.text ? C.ink : c)
            Text(sub).font(ui(11)).foregroundStyle(C.faint).lineLimit(1)
        }.frame(maxWidth: .infinity, alignment: .leading)
    }
}
struct Graph: View {
    var v: [Double], lo: Double, hi: Double, unit: String
    var body: some View {
        Canvas { g, z in
            for k in 0...2 {
                let y = z.height * CGFloat(k) / 2
                var p = Path(); p.move(to: CGPoint(x: 0, y: y)); p.addLine(to: CGPoint(x: z.width, y: y))
                g.stroke(p, with: .color(C.line), lineWidth: 1)
                g.draw(Text(f0(hi - (hi - lo) * Double(k) / 2, unit)).font(mono(9, false)).foregroundColor(C.faint), at: CGPoint(x: 2, y: y + (k == 2 ? -7 : 7)), anchor: .leading)
            }
            let p = v.enumerated().filter { $0.element.isFinite }.map { CGPoint(x: z.width * CGFloat($0.offset) / CGFloat(max(1, v.count - 1)), y: z.height * CGFloat(1 - min(1, max(0, ($0.element - lo) / (hi - lo))))) }
            guard p.count > 1 else { return }
            var l = Path(); l.addLines(p)
            var a = l; a.addLine(to: CGPoint(x: p.last!.x, y: z.height)); a.addLine(to: CGPoint(x: p[0].x, y: z.height)); a.closeSubpath()
            g.fill(a, with: .color(C.ink.opacity(0.10))); g.stroke(l, with: .color(C.ink), lineWidth: 1.5)
        }
    }
}
extension View { @ViewBuilder func dim(_ on: Bool) -> some View { opacity(on ? 0.4 : 1).allowsHitTesting(!on) } }

let pages: [(String, String)] = [("Overview", "gauge.with.dots.needle.50percent"), ("Battery", "battery.75percent"), ("Fans", "fan"), ("Apps", "square.grid.2x2"), ("Keep awake", "cup.and.saucer"), ("Health", "heart.text.square"), ("Settings", "gearshape")]
struct Main: View {
    @ObservedObject var m = Model.shared
    var body: some View {
        HStack(spacing: 14) {
            side
            VStack(alignment: .leading, spacing: 16) {
                head
                ScrollView(.vertical, showsIndicators: false) {
                    Group {
                        switch m.page {
                        case 0: Overview(m: m)
                        case 1: BatteryPage(m: m)
                        case 2: FansPage(m: m)
                        case 3: AppsPage(m: m)
                        case 4: AwakePage(m: m)
                        case 5: HealthPage(m: m)
                        default: SettingsPage(m: m)
                        }
                    }.padding(4)
                }
            }
        }.padding(EdgeInsets(top: 34, leading: 16, bottom: 14, trailing: 14)).frame(minWidth: 860, minHeight: 620).background(Hatch()).ignoresSafeArea().environment(\.colorScheme, .dark)
    }
    var side: some View {
        VStack(alignment: .leading, spacing: 2) {
            wordmark.frame(height: 15).padding(.leading, 10).padding(.top, 14).padding(.bottom, 14)
            ForEach(pages.indices, id: \.self) { i in
                if i == 6 { Spacer() }
                Button { m.page = i } label: {
                    HStack(spacing: 10) {
                        Rectangle().fill(m.page == i ? C.text : .clear).frame(width: 2, height: 16)
                        Image(systemName: pages[i].1).font(.system(size: 13)).frame(width: 18)
                        Text(pages[i].0).font(ui(12.5, m.page == i ? .semibold : .medium))
                        Spacer(minLength: 0)
                    }.foregroundStyle(m.page == i ? C.text : C.sub).frame(height: 32).background(m.page == i ? Color.white.opacity(0.05) : .clear).contentShape(Rectangle())
                }.buttonStyle(.plain)
            }
            Text("Flux \(FLUX_VERSION)").font(ui(10.5)).foregroundStyle(C.faint).padding(.leading, 12).padding(.vertical, 8)
        }.padding(.horizontal, 6).frame(width: 156).frame(maxHeight: .infinity)
            .background(LinearGradient(colors: [C.top, C.bot], startPoint: .top, endPoint: .bottom)).overlay(Rectangle().stroke(C.line)).overlay(Corners().stroke(C.faint.opacity(0.8)))
    }
    var head: some View {
        HStack(alignment: .center) {
            VStack(alignment: .leading, spacing: 2) { Text(pages[m.page].0).font(ui(17, .semibold)).foregroundStyle(C.text); Text(m.info.chip.isEmpty ? "This Mac" : "\(m.info.chip) \u{00B7} \(m.info.ram)").font(ui(11.5)).foregroundStyle(C.sub) }
            Spacer()
            HStack(spacing: 22) {
                quick("CPU", f0(m.s.t(.cpu), "\u{00B0}"), hue(m.s.t(.cpu))); quick("GPU", f0(m.s.t(.gpu), "\u{00B0}"), hue(m.s.t(.gpu)))
                quick("Fans", m.s.fans.isEmpty ? "\u{2013}" : rpm(m.s.fans.map(\.rpm).max() ?? 0), C.text); quick("Power", f1(m.s.sysW, " W"), C.text)
            }
        }.padding(.horizontal, 16).frame(height: 62).background(LinearGradient(colors: [C.top, C.bot], startPoint: .top, endPoint: .bottom)).overlay(Rectangle().stroke(C.line)).overlay(Corners().stroke(C.faint.opacity(0.8))).padding(.horizontal, 4)
    }
    func quick(_ t: String, _ v: String, _ c: Color) -> some View { VStack(alignment: .trailing, spacing: 3) { Text(t).font(ui(10.5)).foregroundStyle(C.faint); Text(v).font(mono(13)).foregroundStyle(c) } }
}
var wordmark: some View { Group { if let u = Bundle.main.url(forResource: "flux_wordmark", withExtension: "png"), let i = NSImage(contentsOf: u) { Image(nsImage: i).resizable().interpolation(.high).scaledToFit() } else { Text("FLUX").font(ui(15, .bold)) } } }

struct Overview: View {
    @ObservedObject var m: Model
    var body: some View {
        let s = m.s
        VStack(spacing: 20) {
            Card { HStack(alignment: .top, spacing: 22) {
                Big(t: "CPU", v: f0(s.t(.cpu), "\u{00B0}"), sub: String(format: "%.0f%% busy", s.cpu * 100), pct: s.cpu * 100, c: hue(s.t(.cpu)))
                Big(t: "GPU", v: f0(s.t(.gpu), "\u{00B0}"), sub: f0(s.gpu, "% busy"), pct: s.gpu.isFinite ? s.gpu : 0, c: hue(s.t(.gpu)))
                Big(t: "Memory", v: f1(s.mem.used, " GB"), sub: "of \(f0(s.mem.total)) GB", pct: s.mem.total > 0 ? s.mem.used / s.mem.total * 100 : 0, c: s.mem.level >= 4 ? C.red : s.mem.level == 2 ? C.amber : C.text)
                Big(t: "Battery", v: s.bat.ok ? "\(s.bat.pct)%" : "\u{2013}", sub: batLine(s.bat), pct: Double(s.bat.pct), c: s.bat.ok && s.bat.pct <= 15 && !s.bat.plugged ? C.red : C.text)
            } }
            HStack(alignment: .top, spacing: 20) {
                Card("Chip temperature", "the last hour") { Graph(v: m.hist.map(\.1), lo: 30, hi: 110, unit: "\u{00B0}").frame(height: 120) }
                Card("Power", "the whole Mac, the last hour") { let hi = max(20, (m.hist.map(\.2).filter(\.isFinite).max() ?? 20) * 1.15); Graph(v: m.hist.map(\.2), lo: 0, hi: hi, unit: " W").frame(height: 120) }
            }
            HStack(alignment: .top, spacing: 20) {
                Card("Cores", "how busy each one is") {
                    HStack(alignment: .bottom, spacing: 5) { ForEach(s.cores.indices, id: \.self) { i in
                        GeometryReader { g in VStack { Spacer(minLength: 0); Rectangle().fill(C.ink).frame(height: max(2, g.size.height * s.cores[i])) } }.background(C.line.opacity(0.5))
                    } }.frame(height: 84)
                }
                Card("Fans", m.cfg.set[0].mode == .auto ? "macOS decides" : m.cfg.set[0].mode.rawValue) {
                    VStack(spacing: 14) { if s.fans.isEmpty { Text("No fan found").font(ui(12)).foregroundStyle(C.faint) }
                        ForEach(s.fans) { f in HStack { Text("Fan \(f.id + 1)").font(ui(12.5)).foregroundStyle(C.text).frame(width: 46, alignment: .leading); Ticks(pct: f.rpm < 1 ? 0 : max(4, f.pct), n: 16); val(rpm(f.rpm)).frame(width: 82, alignment: .trailing) } } }.frame(height: 84)
                }
            }
        }
    }
}
func batLine(_ b: Battery) -> String {
    !b.ok ? "none" : b.charging ? (b.minutes > 0 ? "full in \(hm(b.minutes))" : "charging") : b.plugged ? (b.pct >= 99 ? "full" : b.watts < -1 ? "draining on the charger" : "held at \(b.pct)%") : b.minutes > 0 ? "\(hm(b.minutes)) left" : "on battery"
}
struct BatteryPage: View {
    @ObservedObject var m: Model
    var body: some View {
        let b = m.s.bat, load = m.s.sysW
        VStack(spacing: 20) {
            Card { HStack(alignment: .top, spacing: 22) {
                Big(t: "Charge", v: "\(b.pct)%", sub: batLine(b), pct: Double(b.pct))
                Big(t: b.watts < -0.05 ? "Out of the battery" : "Into the battery", v: f1(abs(b.watts), " W"), sub: String(format: "%.2f V \u{00B7} %.2f A", b.volts, abs(b.amps)), pct: abs(b.watts), c: b.watts > 0.5 ? C.green : C.text)
                Big(t: "From the charger", v: b.plugged ? f1(b.inWatts, " W") : "\u{2013}", sub: b.plugged ? "\(b.adapterW) W charger" : "not plugged in", pct: b.plugged && b.adapterW > 0 && b.inWatts.isFinite ? b.inWatts / Double(b.adapterW) * 100 : 0)
                Big(t: "The Mac uses", v: f1(load, " W"), sub: "everything, screen too", pct: load.isFinite ? load : 0)
            } }
            HStack(alignment: .top, spacing: 20) {
                Card("Battery health") {
                    Row("Capacity", "of what it had when new") { val(f1(b.health, "%"), b.health < 80 ? C.amber : C.text) }; Rule()
                    Row("Holds now") { val("\(b.fullNow) of \(b.design) mAh") }; Rule()
                    Row("Cycles", "Apple rates it for 1,000") { val("\(b.cycles)") }; Rule()
                    Row("Temperature", "best below 35\u{00B0}") { val(f1(b.temp, "\u{00B0}"), hue(b.temp, 38, 42)) }
                }
                Card("Charger") {
                    Row("Now") { val(b.plugged ? "\(b.adapterW) W" : "not plugged in") }; Rule()
                    Row("Agreed with the Mac") { val(b.plugged && b.adapterV > 0 ? String(format: "%.0f V \u{00B7} %.2f A", b.adapterV, b.adapterA) : "\u{2013}") }; Rule()
                    Row("Name") { val(b.adapterName.isEmpty ? "\u{2013}" : String(b.adapterName.prefix(28))) }; Rule()
                    Row("Charge limit", "80 to 100%, in macOS since 26.4") { Button("Battery settings") { open("x-apple.systempreferences:com.apple.Battery-Settings.extension") }.buttonStyle(Btn()) }
                }
            }
        }
    }
}
func open(_ s: String) { if let u = URL(string: s) { NSWorkspace.shared.open(u) } }

// the curve, dragged with the mouse
struct CurveGraph: View {
    @ObservedObject var m: Model
    var c: Curve
    @State private var grab: Int? = nil
    @State private var gid: UUID? = nil
    let x0 = 30.0, x1 = 100.0
    var body: some View {
        GeometryReader { g in
            let L = 38.0, B = 20.0, w = g.size.width - L - 8, h = g.size.height - B - 8
            let X = { (t: Double) in L + w * (t - x0) / (x1 - x0) }, Y = { (p: Double) in 8 + h * (1 - p / 100) }
            Canvas { q, _ in
                for k in 0...4 { var p = Path(); let y = Y(Double(k) * 25); p.move(to: CGPoint(x: L, y: y)); p.addLine(to: CGPoint(x: L + w, y: y)); q.stroke(p, with: .color(C.line)); q.draw(Text("\(k * 25)%").font(mono(9.5, false)).foregroundColor(C.faint), at: CGPoint(x: L - 6, y: y), anchor: .trailing) }
                for t in stride(from: x0, through: x1, by: 10) { q.draw(Text("\(Int(t))\u{00B0}").font(mono(9.5, false)).foregroundColor(C.faint), at: CGPoint(x: X(t), y: 8 + h + 12)) }
                guard let a = c.pts.first, let z = c.pts.last else { return }
                var l = Path(); l.addLines([CGPoint(x: X(x0), y: Y(a.p))] + c.pts.map { CGPoint(x: X($0.t), y: Y($0.p)) } + [CGPoint(x: X(x1), y: Y(z.p))])
                var f = l; f.addLine(to: CGPoint(x: X(x1), y: Y(0))); f.addLine(to: CGPoint(x: X(x0), y: Y(0))); f.closeSubpath()
                q.fill(f, with: .color(C.ink.opacity(0.12))); q.stroke(l, with: .color(C.ink), lineWidth: 2)
                let t = m.s.t(c.sensor)
                if t.isFinite {
                    let x = X(min(x1, max(x0, t)))
                    var p = Path(); p.move(to: CGPoint(x: x, y: 8)); p.addLine(to: CGPoint(x: x, y: 8 + h)); q.stroke(p, with: .color(C.green.opacity(0.8)), style: StrokeStyle(lineWidth: 1, dash: [3, 3]))
                    q.draw(Text("\(f0(t))\u{00B0}").font(mono(10.5)).foregroundColor(C.green), at: CGPoint(x: x + (x > L + w - 40 ? -5 : 5), y: 14), anchor: x > L + w - 40 ? .trailing : .leading)
                }
                for (i, p) in c.pts.enumerated() {
                    let r = CGRect(x: X(p.t) - 5, y: Y(p.p) - 5, width: 10, height: 10)
                    q.fill(Path(roundedRect: r, cornerRadius: 2), with: .color(grab == i ? C.text : C.page)); q.stroke(Path(roundedRect: r, cornerRadius: 2), with: .color(C.text), lineWidth: 2)
                    if grab == i { q.draw(Text("\(Int(p.t.rounded()))\u{00B0}  \(Int(p.p.rounded()))%").font(mono(11)).foregroundColor(C.text), at: CGPoint(x: min(L + w - 34, max(L + 34, X(p.t))), y: max(16, Y(p.p) - 16))) }
                }
            }.contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0).onChanged { e in
                let n = CGPoint(x: x0 + (e.location.x - L) / w * (x1 - x0), y: (1 - (e.location.y - 8) / h) * 100)
                if grab == nil {
                    let d = c.pts.indices.min { hypot(X(c.pts[$0].t) - e.startLocation.x, Y(c.pts[$0].p) - e.startLocation.y) < hypot(X(c.pts[$1].t) - e.startLocation.x, Y(c.pts[$1].p) - e.startLocation.y) }
                    guard let d, hypot(X(c.pts[d].t) - e.startLocation.x, Y(c.pts[d].p) - e.startLocation.y) < 22 else { return }
                    grab = d; gid = c.id
                }
                guard let i = grab, hypot(e.translation.width, e.translation.height) > 2 else { return }
                m.change(c.id) { k in
                    guard k.pts.indices.contains(i) else { return }
                    let lo = i > 0 ? k.pts[i - 1] : CurvePt(t: x0 - 1, p: 0), hi = i < k.pts.count - 1 ? k.pts[i + 1] : CurvePt(t: x1 + 1, p: 100)
                    k.pts[i] = CurvePt(t: min(hi.t - 1, max(lo.t + 1, Double(n.x).rounded())), p: min(hi.p, max(lo.p, Double(n.y).rounded())))
                }
            }.onEnded { _ in grab = nil })
        }
    }
}
struct FansPage: View {
    @ObservedObject var m: Model
    @State private var name = ""
    var body: some View {
        let c = m.cfg.curve(m.edit ?? m.cfg.set[0].curve)
        VStack(spacing: 20) {
            if m.helper != 1 && !m.s.fans.isEmpty {
                Card { Row(m.helper == 2 ? "The fan helper is from an older Flux" : "To control the fans, Flux needs a small helper", "macOS lets only an administrator set a fan. It asks for your password once. Until then the page only shows the speeds.") { Button(m.helper == 2 ? "Update helper" : "Install helper") { m.helperInstall(true) }.buttonStyle(Btn(on: true)) } }
            }
            HStack(alignment: .top, spacing: 20) {
                VStack(spacing: 16) {
                    Card("Control") {
                        let n = max(1, min(2, m.s.fans.count))
                        if n > 1 { Row("Both fans together") { Tog(on: Binding(get: { m.cfg.linked }, set: { v in var x = m.cfg; if !v { x.set[1] = x.set[0] }; x.linked = v; m.cfg = x })) }; Rule() }
                        ForEach(0..<(m.cfg.linked ? 1 : n), id: \.self) { i in
                            if i > 0 { Rule() }
                            fan(i, m.cfg.linked && n > 1 ? "Fans" : "Fan \(i + 1)").dim(m.helper != 1)
                        }
                        if !m.cfg.linked && n > 1 { Text("On M3 and M4 macOS hands over both fans together. If only one is on Auto, it turns like the other.").font(ui(11)).foregroundStyle(C.faint).fixedSize(horizontal: false, vertical: true).padding(.top, 10) }
                    }
                    Card { VStack(spacing: 12) { ForEach(m.s.fans) { f in
                        VStack(spacing: 7) {
                            HStack { Text("Fan \(f.id + 1)").font(ui(12.5)).foregroundStyle(C.text); Text(state(f)).font(ui(11)).foregroundStyle(f.state == 3 ? C.red : C.faint); Spacer(); val(rpm(f.rpm)) }
                            Ticks(pct: f.rpm < 1 ? 0 : max(3, f.pct), n: 24)
                            HStack { Text("\(Int(f.min))").font(mono(10, false)); Spacer(); Text("\(Int(f.max)) rpm").font(mono(10, false)) }.foregroundStyle(C.faint)
                        } }
                        if m.s.fans.isEmpty { Text("This Mac shows no fan").font(ui(12)).foregroundStyle(C.faint) } } }
                }.frame(width: 268)
                Card("Curves", "drag a point") {
                    HStack(spacing: 8) {
                        Menu { ForEach(m.cfg.curves) { k in Button(k.name + (k.builtin ? "" : "  (yours)")) { m.edit = k.id } } } label: { Text(c.name) }.menuStyle(.button).buttonStyle(Btn()).fixedSize()
                        Spacer(minLength: 0)
                        Button("New") { m.newCurve() }.buttonStyle(Btn())
                        if !c.builtin { Button("Delete") { m.deleteCurve(c.id) }.buttonStyle(Btn()) }
                    }; Rule()
                    Row("Follows") { Menu { ForEach(Sensor.allCases) { k in Button(k.rawValue) { m.change(c.id) { $0.sensor = k } } } } label: { Text(c.sensor.rawValue) }.menuStyle(.button).buttonStyle(Btn()).fixedSize() }
                    if !c.builtin {
                        Rule(); Row("Name") { TextField("", text: Binding(get: { c.name }, set: { v in m.change(c.id) { $0.name = v } })).textFieldStyle(.plain).font(ui(12.5)).multilineTextAlignment(.trailing).padding(.horizontal, 8).frame(width: 170, height: 26).background(C.cell).overlay(RoundedRectangle(cornerRadius: 3).stroke(C.line)) }
                    }
                    CurveGraph(m: m, c: c).frame(height: 232).padding(.top, 14)
                    HStack(spacing: 8) {
                        Button("Add point") { add(c) }.buttonStyle(Btn()).dim(c.pts.count >= 10)
                        Button("Remove point") { if c.pts.count > 2 { m.change(c.id) { $0.pts.remove(at: $0.pts.count / 2) } } }.buttonStyle(Btn()).dim(c.pts.count <= 2)
                        Spacer()
                        if m.cfg.set[0].mode != .curve || m.cfg.set[0].curve != c.id { Button("Use this curve") { m.cfg.set[0].curve = c.id; m.setMode(0, .curve) }.buttonStyle(Btn(on: true)).dim(m.helper != 1) }
                    }.padding(.top, 12)
                    Text(((c.pts.first?.p ?? 1) < 0.5 ? "Below \(Int(c.pts.first?.t ?? 0))\u{00B0} macOS has the fans, and may switch them off." : "The fans always turn with this curve.") + (c.builtin ? " Changing a ready-made curve makes your own copy." : "")).font(ui(11)).foregroundStyle(C.faint).fixedSize(horizontal: false, vertical: true).padding(.top, 10)
                }
            }
            Text("Auto is Apple's own control. If Flux quits, stops or the Mac sleeps, the fans go back to it within 10 seconds. At 100\u{00B0} they run at full speed whatever the curve says.").font(ui(11)).foregroundStyle(C.faint).frame(maxWidth: .infinity, alignment: .leading)
        }
    }
    func add(_ c: Curve) {                                                // in the widest gap
        m.change(c.id) { k in
            guard let i = (1..<k.pts.count).max(by: { k.pts[$0].t - k.pts[$0 - 1].t < k.pts[$1].t - k.pts[$1 - 1].t }), k.pts[i].t - k.pts[i - 1].t >= 2 else { return }
            k.pts.insert(CurvePt(t: ((k.pts[i].t + k.pts[i - 1].t) / 2).rounded(), p: ((k.pts[i].p + k.pts[i - 1].p) / 2).rounded()), at: i)
        }
    }
    func state(_ f: Fan) -> String { let a = m.cfg.of(f.id).mode; return f.state == 2 ? "Flux" : f.state == 1 ? "taking over\u{2026}" : f.state == 3 ? "refused" : a == .auto || m.helper == 0 ? "macOS" : "macOS, below the curve" }
    @ViewBuilder func fan(_ i: Int, _ t: String) -> some View {
        let st = m.cfg.set[i]
        VStack(alignment: .leading, spacing: 11) {
            Text(t).font(ui(12.5)).foregroundStyle(C.text)
            Seg(items: FanMode.allCases.map { ($0, $0.rawValue) }, sel: Binding(get: { st.mode }, set: { m.setMode(i, $0) }))
            if st.mode == .curve {
                Menu { ForEach(m.cfg.curves) { k in Button(k.name) { m.cfg.set[i].curve = k.id; m.edit = k.id } } } label: { Text("Curve: \(m.cfg.curve(st.curve).name)") }.menuStyle(.button).buttonStyle(Btn()).fixedSize()
            }
            if st.mode == .fixed {
                HStack { Slider(value: Binding(get: { st.pct }, set: { m.cfg.set[i].pct = $0.rounded() }), in: 0...100).tint(C.ink); val("\(Int(st.pct))%").frame(width: 42, alignment: .trailing) }
            }
        }
    }
}
struct AppsPage: View {
    @ObservedObject var m: Model
    @State private var by = 0
    @State private var ask: AppUse? = nil
    var body: some View {
        let l = m.apps.sorted { by == 0 ? ($0.watts, $0.cpu) > ($1.watts, $1.cpu) : by == 1 ? $0.cpu > $1.cpu : $0.mem > $1.mem }.prefix(16)
        let top = max(0.001, l.map { by == 0 ? $0.watts : by == 1 ? $0.cpu : $0.mem }.max() ?? 1)
        VStack(alignment: .leading, spacing: 14) {
            HStack { Seg(items: [(0, "Power"), (1, "CPU"), (2, "Memory")], sel: $by); Spacer(); Text(String(format: "Memory %.1f of %.0f GB \u{00B7} swap %.1f GB", m.s.mem.used, m.s.mem.total, m.s.mem.swap)).font(ui(11.5)).foregroundStyle(m.s.mem.level >= 4 ? C.red : m.s.mem.level == 2 ? C.amber : C.sub) }
            Card(pad: 8) {
                HStack { Text("App").frame(maxWidth: .infinity, alignment: .leading); Text("Power").frame(width: 74, alignment: .trailing); Text("CPU").frame(width: 66, alignment: .trailing); Text("Memory").frame(width: 78, alignment: .trailing); Color.clear.frame(width: 62, height: 1) }.font(ui(11)).foregroundStyle(C.faint).padding(.horizontal, 8).padding(.vertical, 6)
                if l.isEmpty { Text("Measuring\u{2026}").font(ui(12)).foregroundStyle(C.faint).padding(20).frame(maxWidth: .infinity) }
                ForEach(Array(l)) { a in
                    HStack {
                        HStack(spacing: 9) {
                            Group { if let i = a.icon { Image(nsImage: i).resizable() } else { Image(systemName: "terminal").foregroundStyle(C.faint) } }.frame(width: 18, height: 18)
                            Text(a.name).font(ui(12.5)).foregroundStyle(C.text).lineLimit(1)
                            if a.procs > 1 { Text("\(a.procs)").font(mono(10, false)).foregroundStyle(C.faint) }
                        }.frame(maxWidth: .infinity, alignment: .leading)
                        val(a.watts < 0.05 ? "\u{2013}" : f1(a.watts, " W"), a.watts > 8 ? C.amber : C.text).frame(width: 74, alignment: .trailing)
                        val(f0(a.cpu, "%"), a.cpu > 90 ? C.amber : C.sub).frame(width: 66, alignment: .trailing)
                        val(a.mem >= 1 ? f1(a.mem, " GB") : f0(a.mem * 1024, " MB"), C.sub).frame(width: 78, alignment: .trailing)
                        Group { if a.regular && a.id != Int(ProcessInfo.processInfo.processIdentifier) { Button("Quit") { ask = a }.buttonStyle(Btn()) } else { Color.clear.frame(height: 28) } }.frame(width: 62, alignment: .trailing)
                    }.padding(.horizontal, 8).padding(.vertical, 3)
                        .background(alignment: .leading) { GeometryReader { g in Rectangle().fill(Color.white.opacity(0.035)).frame(width: g.size.width * min(1, (by == 0 ? a.watts : by == 1 ? a.cpu : a.mem) / top)) } }
                }
            }
            Text("An app counts with all its helper processes. macOS's own system processes are not listed: they can't be read without administrator rights.").font(ui(11)).foregroundStyle(C.faint)
        }.confirmationDialog("Quit \(ask?.name ?? "")?", isPresented: Binding(get: { ask != nil }, set: { if !$0 { ask = nil } })) {
            Button("Quit") { if let a = ask { NSRunningApplication(processIdentifier: Int32(a.id))?.terminate(); m.add("Asked \(a.name) to quit") }; ask = nil }
        } message: { Text("It can still ask you to save your work.") }
    }
}
struct AwakePage: View {
    @ObservedObject var m: Model
    @State private var jobs: [(Int32, String)] = []
    var body: some View {
        VStack(spacing: 20) {
            Card { Row(m.awakeOn ? "This Mac stays awake" : "This Mac sleeps as usual", m.awakeOn ? (m.awakeUntil.map { "until \($0.formatted(date: .omitted, time: .shortened))" } ?? (m.awakePid != 0 ? "until \(m.awakeName) finishes" : "until you switch it off")) : "as set in macOS") { Tog(on: Binding(get: { m.awakeOn }, set: { m.awake($0) })) } }
            HStack(alignment: .top, spacing: 20) {
                Card("For a while") {
                    HStack(spacing: 8) { ForEach([(30, "30 min"), (60, "1 h"), (120, "2 h"), (300, "5 h")], id: \.0) { x in Button(x.1) { m.awake(true, x.0) }.buttonStyle(Btn()) } }
                    Rule(); Row("Keep the screen on too", "off: only the work goes on") { Tog(on: Binding(get: { m.awakeScreen }, set: { v in m.awakeScreen = v; if m.awakeOn { let l = m.awakeUntil.map { max(1, Int($0.timeIntervalSinceNow / 60)) } ?? 0; m.awake(true, l, pid: m.awakePid, name: m.awakeName) } })) }
                    Rule(); Text("With the lid closed the Mac still sleeps, unless a screen and power are connected. On battery, Flux lets it sleep at 15%.").font(ui(11)).foregroundStyle(C.faint).fixedSize(horizontal: false, vertical: true)
                }
                Card("Until a job finishes", "running now") {
                    if jobs.isEmpty { Text("No command-line job is running (claude, node, python, cargo, ffmpeg\u{2026}).").font(ui(12)).foregroundStyle(C.faint).fixedSize(horizontal: false, vertical: true) }
                    ForEach(jobs.prefix(6), id: \.0) { j in Row(j.1, "process \(j.0)") { Button("Until it ends") { m.awake(true, pid: j.0, name: j.1) }.buttonStyle(Btn()) }.padding(.vertical, 4) }
                    Button("Look again") { jobs = m.jobs() }.buttonStyle(Btn()).padding(.top, 10)
                }
            }
        }.onAppear { jobs = m.demo ? [(4121, "claude"), (4180, "node")] : m.jobs() }
    }
}
struct HealthPage: View {
    @ObservedObject var m: Model
    var body: some View {
        HStack(alignment: .top, spacing: 20) {
            VStack(alignment: .leading, spacing: 14) {
                Card("Health", "what Flux watches") {
                    let h = m.health()
                    ForEach(h) { x in
                        HStack(alignment: .firstTextBaseline, spacing: 10) { Circle().fill([C.faint, C.green, C.amber, C.red][x.state]).frame(width: 7, height: 7).alignmentGuide(.firstTextBaseline) { $0[.bottom] }; Text(x.id).font(ui(12.5, .semibold)).foregroundStyle(C.text).frame(width: 78, alignment: .leading); Text(x.text).font(ui(12)).foregroundStyle(C.sub).fixedSize(horizontal: false, vertical: true); Spacer(minLength: 0) }
                        if x.id != h.last?.id { Rule() }
                    }
                }
                HStack(spacing: 8) { Button("Report") { m.report() }.buttonStyle(Btn()); Button("Copy diagnostics") { m.diagnostics() }.buttonStyle(Btn()) }
                Text("The report is a page in Documents with the serial number, the battery and the drive over time. Cmd+P saves it as PDF.").font(ui(11)).foregroundStyle(C.faint).fixedSize(horizontal: false, vertical: true)
            }
            Card("Log", "newest first") {
                if m.log.isEmpty { Text("Nothing yet").font(ui(12)).foregroundStyle(C.faint) }
                VStack(alignment: .leading, spacing: 11) { ForEach(m.log.prefix(12)) { l in
                    HStack(alignment: .top, spacing: 9) {
                        Text(l.at.formatted(date: .omitted, time: .shortened)).font(mono(10.5, false)).foregroundStyle(C.faint).frame(width: 58, alignment: .leading)
                        VStack(alignment: .leading, spacing: 2) { Text(l.text).font(ui(12)).foregroundStyle(l.warn ? C.amber : C.text); if !l.why.isEmpty { Text(l.why).font(ui(11)).foregroundStyle(C.faint) } }.fixedSize(horizontal: false, vertical: true)
                    } } }
            }
        }
    }
}
struct SettingsPage: View {
    @ObservedObject var m: Model
    @State private var login = false
    var body: some View {
        HStack(alignment: .top, spacing: 20) {
            Card("Menu bar", "what it shows") {
                Row("Temperature") { Tog(on: Binding(get: { m.mbTemp }, set: { m.mbTemp = $0; m.onTick?() })) }; Rule()
                Row("Power", "what the Mac uses, in watts") { Tog(on: Binding(get: { m.mbWatt }, set: { m.mbWatt = $0; m.onTick?() })) }; Rule()
                Row("Fan speed") { Tog(on: Binding(get: { m.mbFan }, set: { m.mbFan = $0; m.onTick?() })) }; Rule()
                Row("Charging power", "watts into or out of the battery") { Tog(on: Binding(get: { m.mbBat }, set: { m.mbBat = $0; m.onTick?() })) }
            }
            VStack(spacing: 20) {
                Card("General") {
                    Row("Start with the Mac") { Tog(on: Binding(get: { login }, set: { v in setLogin(v) })) }; Rule()
                    Row("Notifications", "heat, memory, a weak charger, the drive") { Tog(on: $m.alerts) }; Rule()
                    Row("Fan helper", m.helper == 0 ? "not installed" : m.helper == 2 ? "from an older Flux" : "installed") { Button(m.helper == 1 ? "Remove" : m.helper == 2 ? "Update" : "Install") { m.helperInstall(m.helper != 1) }.buttonStyle(Btn()) }
                }
                Card("Updates", "signed, from GitHub") {
                    Row("Version \(FLUX_VERSION)", m.upd) { Button(m.updVer.isEmpty ? "Check for updates" : "Install \(m.updVer)") { Updater.check(manual: true, install: true) }.buttonStyle(Btn(on: !m.updVer.isEmpty)) }; Rule()
                    Row("Look by itself", "every 6 hours; installs only when you click") { Tog(on: $m.autoCheck) }
                }
            }
        }.onAppear { login = !m.demo && SMAppServiceOn() }
    }
    func setLogin(_ v: Bool) { do { try loginSet(v) } catch { m.add("Start with the Mac could not be changed", why: error.localizedDescription, warn: true) }; login = SMAppServiceOn() }
}
// the panel under the menu-bar icon
struct Panel: View {
    @ObservedObject var m = Model.shared
    var open: () -> Void
    var body: some View {
        let s = m.s, b = s.bat
        VStack(alignment: .leading, spacing: 0) {
            HStack { wordmark.frame(height: 12); Spacer(); Button("Open") { open() }.buttonStyle(Btn()) }.padding(.bottom, 14)
            HStack(spacing: 18) { Big(t: "CPU", v: f0(s.t(.cpu), "\u{00B0}"), sub: f0(s.cpu * 100, "% busy"), pct: s.cpu * 100, c: hue(s.t(.cpu))); Big(t: "GPU", v: f0(s.t(.gpu), "\u{00B0}"), sub: f0(s.gpu, "% busy"), pct: s.gpu.isFinite ? s.gpu : 0, c: hue(s.t(.gpu))) }; Rule()
            Row("Fans") { val(s.fans.isEmpty ? "\u{2013}" : s.fans.map { rpm($0.rpm) }.joined(separator: " \u{00B7} ")) }
            Seg(items: FanMode.allCases.map { ($0, $0.rawValue) }, sel: Binding(get: { m.cfg.set[0].mode }, set: { m.setMode(0, $0) })).padding(.top, 9).dim(m.helper != 1)
            if m.cfg.set[0].mode == .curve { Menu { ForEach(m.cfg.curves) { k in Button(k.name) { m.cfg.set[0].curve = k.id; m.edit = k.id } } } label: { Text("Curve: \(m.cfg.curve(m.cfg.set[0].curve).name)") }.menuStyle(.button).buttonStyle(Btn()).fixedSize().padding(.top, 8) }
            Rule()
            Row("Battery \(b.pct)%", batLine(b)) { val(b.watts > 0.05 ? "+" + f1(b.watts, " W") : f1(b.watts, " W"), b.watts > 0.5 ? C.green : C.text) }
            if b.plugged { Row("Charger", "\(b.adapterW) W") { val(f1(b.inWatts, " W")) }.padding(.top, 9) }
            Row("The Mac uses") { val(f1(s.sysW, " W")) }.padding(.top, 9)
            Row("Memory", s.mem.swap > 0.05 ? f1(s.mem.swap, " GB swap") : "") { val("\(f1(s.mem.used)) of \(f0(s.mem.total)) GB", s.mem.level >= 4 ? C.red : s.mem.level == 2 ? C.amber : C.text) }.padding(.top, 9); Rule()
            Row("Keep awake", m.awakeOn ? (m.awakeUntil.map { "until \($0.formatted(date: .omitted, time: .shortened))" } ?? (m.awakePid != 0 ? "until \(m.awakeName) finishes" : "")) : "") { Tog(on: Binding(get: { m.awakeOn }, set: { m.awake($0) })) }
        }.padding(16).frame(width: 316).background(Hatch()).environment(\.colorScheme, .dark)
    }
}
