// a member a class's dynamic `Self` has not, and `Self.Type`, `T.Type` as a value's type
protocol Describing { static var label: String { get } }
extension Describing { static func hello() -> String { "hi " + label } }
class Base {
  class var kind: String { "b" }
  static let shared = 1
  required init() {}
  func copy() -> Self { Self() }
}
extension Base { static func ext() -> Int { 1 } }
class Leaf: Base, Describing {
  static var label: String { "leaf" }
  func good() {
    _ = Self.kind; _ = Self.shared; _ = Self.ext(); _ = Self.hello(); _ = Self.label
    _ = Self.init(); _ = Self.self
  }
  func bad() {
    _ = Self.nosuch
    _ = Self.nosuch()
    let _: Int = Self.self
    let _: Int = Self.kind.self
  }
}
func generic<T: Describing>(_: T) {
  let _: Int = T.self
  let _: T.Type = T.self
  let _: Describing.Type = T.self
}
struct Plain {
  func f() { _ = Self.nosuch; let _: Int = Self.self }
}
