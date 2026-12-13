enum E: Error { case a(Int), b(Int), c }
func t(_ e: E) -> Int {
  switch e {
  case .a(let x) where x > 0, .b(let x) where x < 0: return x
  case let .a(y), let .b(y): return y
  case .c: return 0
  }
}
func f() throws {}
func g() { do { try f() } catch E.a(let v), E.b(let v) { print(v) } catch {} }
