struct Inner { var v: Int = 0 }
class C {
  var n = 0
  let c = 1
  var i = Inner()
  func m() {
    let g: KeyPath<C, String> = \Self.n
    let h: String = self[keyPath: \Self.n]
    let j: Int = self[keyPath: \Self.i.v]
    let k: KeyPath<C, Int> = \Self.c
    let l: ReferenceWritableKeyPath<C, Int> = \Self.n
    let o: PartialKeyPath<C> = \Self.n
    _ = (g, h, j, k, l, o)
  }
}
final class D: C {
  func dm() {
    let a: KeyPath<D, Int> = \Self.n
    _ = a
  }
}
