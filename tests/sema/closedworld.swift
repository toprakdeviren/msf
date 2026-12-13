import Foundation

// Closed-world false-positive guards; the only real error is b.bar

#if os(iOS)
let onlyOnIOS = UIScreen.main
#elseif !os(macOS)
let elsewhere = NSFooBar()
#else
let onMac = 1
#endif

class Holder {
  let d = 1
  lazy var x: Int = self.d
  func f(_ o: (Int, Int)?) -> Int {
    guard case let (a, b)? = o else { return 0 }
    switch (o, o) {
    case let (l as Any, r): _ = (l, r)
    default: break
    }
    return a + b
  }
}

extension UnicodeScalar { var small: Bool { value < 128 } }

func g(op: nonisolated(nonsending) () async -> Void) {}

@dynamicMemberLookup
struct Dyn { subscript(dynamicMember k: String) -> Int { 1 } }
struct Plain {}
func h(a: Dyn, b: Plain) { _ = a.anything; _ = b.bar }

func p(list: UnsafeRawPointer) -> Int {
  let pkt = list + 8
  return Int(pkt.load(fromByteOffset: 0, as: UInt32.self)) + Int(memcmp(list, pkt, 1)) + Int(strlen("x"))
}

struct P1 { var length = 0 }
struct P2 { var wordCount = 0 }
extension P1 { struct Seq { let p: UnsafePointer<P1>; var n: Int { p.pointee.length } } }
extension P2 { struct Seq { let p: UnsafePointer<P2>; var n: Int { p.pointee.wordCount } } }

final class Q: Equatable { let v = 0 }
func == (l: Q, r: Q) -> Bool { l.v == r.v }

struct Rec: Codable {
  var name: String
  init(from decoder: Decoder) throws {
    let c = try decoder.container(keyedBy: CodingKeys.self)
    name = try c.decode(String.self, forKey: .name)
  }
}

func err() -> [String: Any] { CocoaError(.fileNoSuchFile).userInfo }

#if canImport(Foundation)
@available(macOS 10.0, *)
private func hidden() -> Int { 1 }
@available(macOS 10.0, *)
func shown() -> Int { hidden() }
#endif

// Type inference: fallback guess in ambiguous context
struct Pose { var a = 0; static func * (l: Pose, r: Pose) -> Pose { l } }
struct Pt { var x = 0.0 }
extension Pt { static func * (l: Pose, r: Pt) -> Pt { r } }
func op(l: Pose, c: Pt) -> Double { let p = l * c; return p.x }

struct Fail { init?(s: String) {}; var v: Int { 1 } }
func iuo() -> Int! { 1 }
struct Box { var r: Range<Int>? }
func opt(s: String, b: Box) {
  _ = Int(s).map { $0 + 1 }
  _ = Fail(s: s).map { $0.v }
  _ = iuo().map { $0 }
  _ = (b.r?.upperBound).map { $0 + 1 }
}

enum Sets { static let user = Pt(); static let reg = user }
func sets() -> Double { Sets.reg.x }

struct Coded: Codable { var a = 1 }
func enc(c: Coded, e: Encoder) throws { try c.encode(to: e) }

protocol Enc { static func enc(_ v: Int) -> Int }
extension RawRepresentable where RawValue: Enc { static func g() -> Int { RawValue.enc(1) } }

@resultBuilder enum Builder { static func buildBlock(_ x: Int...) -> Int { 0 } }
protocol HasBody { @Builder var body: Int { get } }
struct Bodied: HasBody { var body: Int { 1 } }
