// `Self` in a class as an expression: its static members, its methods, `Self.self`
class Base {
  static let count = 1
  static var shared = 3
  var n = 2
  required init() {}
  static func make() -> Self { Self() }
  func f() {
    let _: String = Self.count
    let _: String = Self.make().n
    let _: String = Self().n
    let _: String = Self.shared
    let t = Self.self
    let _: String = t.count
    let _: Int = Self.count + 1
    Self.shared += 1
    Self.shared = 4
    let _: [Int] = [Self.count, 2]
    let _: Int = type(of: self).count
  }
}
final class Leaf { static let tag = "x"; func f() { let _: Int = Self.tag } }
struct Plain { static let tag = "x"; func f() { let _: Int = Self.tag } }
