struct S { var x: Int; let y: String }
final class C { var n: Int = 0 }
struct Outer { struct Inner { var v: Int } }
let a = \S.x
let c = \Q.x
let d = \C.n
let e = \Outer.Inner.v
let f = \[Int].count
let g: KeyPath<S, Int> = \.x
