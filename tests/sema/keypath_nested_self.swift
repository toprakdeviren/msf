struct Outer { struct Inner { var v: Int }; var i: Inner }
struct G<E> { var item: E; var n: Int
  func test() {
    let a: String = self[keyPath: \Self.item]
    let b: String = self[keyPath: \Self.n]
    let c: String = self[keyPath: \G<E>.n]
  }
}
extension Array {
  func test() { let a: String = self[keyPath: \Self.count] }
}
protocol P { var pv: Int { get } }
extension P {
  func test() { let a: String = self[keyPath: \Self.pv] }
}
func test(_ o: Outer, _ i: Outer.Inner) {
  let a: String = i[keyPath: \Outer.Inner.v]
  let b: String = o[keyPath: \Outer.i.v]
  let d: [AnyKeyPath] = [\Outer.i, \Outer.Inner.v]
  let e: [PartialKeyPath<Outer>] = [\Outer.i, \.i.v]
}
