// Inherited initializers, nested type memberwise initializer, designated initializer calling self.init
class A { init(x: Int) {} }
class B: A {}
let b = B(x: 1)
let c = B(y: 1)
struct S { struct T { var v: Int } }
let t = S.T(v: 1)
let u = S.T(w: 1)
class E: A { override init(x: Int) { super.init(x: x) }; init(z: Int) { self.init(x: z) } }
