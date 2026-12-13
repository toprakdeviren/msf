@propertyWrapper
struct W {
    var wrappedValue: Int
    init(wrappedValue: Int) { self.wrappedValue = wrappedValue }
}
@propertyWrapper
struct D {
    var wrappedValue: Double
    init(wrappedValue: Double) { self.wrappedValue = wrappedValue }
}
// A wrapped property with a value is a parameter with a default (its type: the wrapper's value
// member's, not the value's)
struct A { @W var w = 1 }
struct B { @D var d = 1; var n = 2 }
struct C { @D var d: Double = 1.5; @W var w = 3 }
final class M { @W var w = 1 }
let a1: String = A()
let a2: String = A(w: 3)
let b1: String = B(d: 1.5)
let b2: String = B(d: 2, n: 3)
let b3: String = B(n: 3)
let c1: String = C(d: 2.5, w: 4)
let c2: String = C()
let m1 = M(w: 1)
let ok1 = A(w: 1)
let ok2 = B(d: 1.5, n: 2)
let ok3 = M()
