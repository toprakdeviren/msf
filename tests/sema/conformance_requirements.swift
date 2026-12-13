// Protocol requirements: missing witness, labels, return type, synthesized conformance; valid cases have no diagnostics
protocol Drawable { func draw() -> Int }
struct Circle: Drawable { func draw() -> Bool { return true } }
protocol P1 { func f(_ a: Int, _ b: Int) -> Int }
struct S1: P1 { func f(_ a: Int) -> Int { return a } }
protocol P2 { func draw(at p: Int) }
struct S2: P2 { func draw(in p: Int) { } }
protocol P3 { func f(_ x: Int) -> Int }
struct S3: P3 { func f(_ y: Int) -> Int { return y } }
protocol P4 { func f(x: Int) -> Int }
struct S4: P4 {
  func f(y: Int) -> Int { return y }
  func f(z: Int) -> Int { return z }
}
enum Raw: Int, Comparable { case a = 1, b }
class K: Equatable { var x = 0 }
struct Q: Equatable { var x = 0 }
protocol P5 { var v: Int { get } }
struct S5: P5 { let v = 1 }
struct S6: P5 {}
enum PayloadKey: CodingKey { case a(Int) }
enum Fine: CodingKey { case a, b }
enum Order: Comparable { case up, down }
enum Level: Int, Comparable {
  case low = 1, high
  static func < (l: Level, r: Level) -> Bool { l.rawValue < r.rawValue }
}
struct Wire: Codable, Hashable { var a = 0; var b = "" }
protocol Shape { func area() -> Double; static func make() -> Self }
extension Shape { func area() -> Double { 0 } }
final class Square: Shape { static func make() -> Square { Square() } }
class Base { func area() -> Double { 1 } }
final class Derived: Base, Shape { static func make() -> Derived { Derived() } }
struct NotLiteral {}
enum Holder: NotLiteral { case a }
