struct U {
  init(a: Int) {}
  @available(*, deprecated) init(p: String) { self.init(a: 1) }
}
extension U {
  init(q: String) { self.init(p: q) }
}
let u = U(p: "x")
struct M { var v: Int }
extension M { init(w: Int) throws { self.init(v: w) } }
