class A {}
class B: A {}
protocol P {}
struct Q: P {}
func takesA(_ a: A) {}
func takesOpt(_ x: Int?) {}
func takesP(_ p: P) {}
func takesAny(_ x: Any) {}
func takesF(_ f: (Int) -> Int?) {}
func h(_ s: [AnyHashable]) {}
takesA(B())
takesOpt(5)
let n = 3
takesOpt(n)
takesP(Q())
takesAny(n)
takesF { $0 + 1 }
let i: Int! = 4
let j: Int = i
let opt: B? = B()
let a: A? = opt
h([1, "x"])
