// Implicit initializers: memberwise (struct), init() (class); explicit init suppresses it, extension init preserves it
struct A { var x: Int; var y: Int = 0; let z = 1; var o: Int?; let p: Int?; static var s = 1; var c: Int { 1 }; lazy var l = 2 }
let a1 = A(x: 1, p: nil)
let a2 = A(x: 1, y: 2, o: 3, p: nil, l: 4)
let a3 = A(p: nil)
let a4 = A(x: 1, z: 2, p: nil)
let a5 = A()
struct B { var x = 1 }
let b1 = B()
let b2 = B(x: 2)
let b3 = B(y: 2)
struct C { var x: Int; init(q: Int) { x = q } }
let c1 = C(x: 1)
struct D { var x: Int }
extension D { init(d: Int) { self.init(x: d) } }
let d1 = D(x: 1)
let d2 = D(d: 1)
let d3 = D(e: 1)
class K { var x = 1 }
let k1 = K()
let k2 = K(x: 1)
struct G<T> { var v: T; var w: [T] }
let g1 = G(v: 1, w: [1])
let g2 = G(w: [1], v: 1)
struct E { var a: Int, b: Int }
let e1 = E(a: 1)
struct W { @available(*, deprecated) var x: Int }
let w1 = W(x: 1)
struct V { var (a, b): (Int, Int) }
let v1 = V(a: 1, b: 2)
