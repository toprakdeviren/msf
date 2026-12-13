// `Self` as a value in a struct (its static members, its initializer, `Self.self`): the type
// itself. Not known, a loop over `Self.sorted` took its element's type from the body
// (`largest = u`: a `String?`), and `pick(u)` was reported.
struct Rel {
  static let sorted: [String] = ["a", "b"]
  static func make() -> Int { 1 }
  init() {}
  func pick(_ s: String) -> Bool { !s.isEmpty }
  func largest() -> String? {
    var largest: String? = nil
    for u in Self.sorted {
      if pick(u) { largest = u }
    }
    let made = Self()
    _ = (made, Self.make(), Self.self)
    return largest
  }
}
