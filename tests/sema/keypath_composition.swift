struct P { var name: String = ""; var age: Int = 0 }
struct Cmp<Compared> {
  init<Value>(_ keyPath: any KeyPath<Compared, Value> & Sendable, order: Int = 0) where Value: Comparable {}
  func value(_ x: Compared, _ k: any KeyPath<Compared, Int> & Sendable) -> Int { x[keyPath: k] }
}
func take<R, V>(_ k: any KeyPath<R, V> & Sendable) -> V? { nil }
func test(_ p: P) {
  let a: String = take(\P.age)
  let b: String = Cmp(\P.age).value(p, \.age)
  let c: Int = Cmp(\P.name).value(p, \.age)
  let d: String = p[keyPath: \.age]
}
