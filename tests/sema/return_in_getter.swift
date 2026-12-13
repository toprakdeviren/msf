func f() -> Double {
  enum A { case t(String), u(String, Int)
    var value: String { switch self { case let .t(v), let .u(v, _): return v } }
  }
  return 1
}
struct S { subscript(i: Int) -> String { return 1 } }
