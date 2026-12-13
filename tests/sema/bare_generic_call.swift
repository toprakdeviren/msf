// a generic type called without its arguments: of new variables the initializer's arguments
// tell (`G(v: 1, w: [1])`: G<Int>); a method's own `<T>` is not the type's T it hides; a
// declaration's value is not told by a later use (`b.map { String($0) }`: b stays Box<Int>)
struct G<T> { var v: T; var w: [T] }
let g = G(v: 1, w: [1])
let gv = g.v
let n: String = gv
struct B<T> {
  let v: T
  func m<T>(_ x: T) -> T { x }
  func map<U>(_ transform: (T) -> U) -> B<U> { B<U>(v: transform(v)) }
}
let r = B(v: 1).m("a")
let k: Int = r
let b = B(v: 42)
let s = b.map { String($0) }
