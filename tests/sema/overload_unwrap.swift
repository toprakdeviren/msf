let o: Int? = 1
let xs = [1, 2]
func f(_ x: Int) -> Int { x }
func f(_ x: String) -> Int { 0 }
let r1 = f(o)
let r2 = xs[o]
struct S { subscript(i: Int) -> Int { 0 }; subscript(s: String) -> Int { 0 } }
let r3 = S()[o]
