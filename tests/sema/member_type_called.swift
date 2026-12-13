// A nested type called through its owner (`Comps.In(x: 0)`, `Field.Opt(rawValue: 0)` of an
// alias): its initializer, as when called by its own name.
struct Comps {
  struct Field { enum Opt: Int { case a, b; init?(c: Int) { self.init(rawValue: c) } } }
  struct In { init(x: Int) {} }
}
struct Rel {
  typealias Field = Comps.Field
  func pick(_ cap: Int) -> Comps.In? {
    guard let capF = Field.Opt(c: cap), let o = Comps.Field.Opt(rawValue: 0) else { return nil }
    let made: Comps.In = Comps.In(x: o.rawValue)
    let wrong: Int = Comps.In(x: capF.rawValue)
    _ = wrong
    return made
  }
}
