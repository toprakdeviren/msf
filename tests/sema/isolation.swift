@MainActor final class M { var name = ""
  func f() {}
  nonisolated init() { f() }
  deinit { print(self.f()) }
  func g() { f() }
}
actor A { var n: Int
  func k() { n += 1 }
  init(n: Int) { self.n = n }
  func ok() { k() }
}
extension A { init(m: Int) { self.init(n: m); self.k() } }
actor B { var n = 0
  let k = 1
  func f(_ o: B) -> Int { o.n + o.k + self.n }
  init(n: Int) { self.n = n; let g = { @Sendable in print(self.n) }; g() }
}
actor C { var m = 0 }
actor D { var n: Int
  init(b: C) async { self.n = b.m }
  func g(b: C) async -> Int { b.m }
  func h(b: C) -> Int { b.m }
}
func zz(b: C) -> Int { b.m }
func ww(b: C) async -> Int { b.m }
