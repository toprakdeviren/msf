protocol Q { func d() -> String }
struct K<Root> { let root: Root }
extension K: Q where Root: Q {
  func d() -> String { root.d() }
}
func g<T>(_ t: T) -> String where T: Q { t.d() }
protocol P2 {}
extension P2 { func d() -> String { "" } }
struct E<each I: P2> {
  let input: (repeat each I)
  func f() { repeat print((each input).d()) }
}
extension K where Root: Q { func e() -> Int { root.d() } }
