// a key path with its root written is typed where nothing takes it (`let _ =`, a tuple, an attribute's argument)
struct P { var n = 1; var s = "a"; func method() -> Int { 1 } }
@propertyWrapper struct Env<V> { var wrappedValue: V; init(_ path: KeyPath<P, V>) { fatalError() } }
struct Holder {
  @Env(\P.n) var count: Int
  @Env(\P.zzz) var other: Int
  func use() {
    let _ = \P.n
    let _ = \P.nosuch
    let _ = (\P.n, 1)
    let _ = (\P.nosuch2, 1)
    let _ = \P.method
    _ = \P.method
  }
}
