// a value of a function type called takes its type's parameters (`f(1)` of `f: (Int) -> Int`);
// a candidate whose result does not convert to the type expected is kept when no other's does:
// the conversion reported
let f: (Int) -> Int = { $0 }
let n: String = f(1)
func g(_ x: Int) -> Int { x }
let m: String = g(1)
