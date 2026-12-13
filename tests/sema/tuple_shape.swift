// A tuple's and a function's shape (the labels, the words around parameters) is structure, not the
// type's name: it is written back in a message, and a function value inside a tuple has its effects
// looked at (a rethrows function's value throws).
func thrower(_ x: Int) throws -> Int { x }
func rethrower(_ f: () throws -> Int) rethrows -> Int { try f() }
let pair: ((Int) -> Int, Int) = (thrower, 1)
let pairs: [((Int) -> Int, Int)] = [(thrower, 1)]
func take(_ p: ((Int) -> Int, Int)) {}
take((thrower, 2))
let rv: (() -> Int) -> Int = rethrower
let labeled: (lo: Int, hi: Int) = (lo: 1, hi: 2)
let wrong: (a: Int, b: Int) = labeled
let ctx: (inout Int) -> Void = { (x: Int) in print(x) }
let vv: (Int...) -> Int = { _ in 1 }
let vf: Int = vv
let io: (inout Int, String) -> Void = { _, _ in }
let iof: (Int, String) -> Void = io
