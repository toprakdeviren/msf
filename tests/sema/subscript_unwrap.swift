struct B { var c: Int = 0 }
struct A { var b: B = B(); func f(_ x: Int) -> Int { x } }
var a: A? = A()
let xs = [1, 2]
func h(_ x: Int) -> Int { x }
let r = xs[a?.b.c]
