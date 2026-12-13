// A parameter's `inout` is part of a function type: a value of `(Int) -> ()` is not a
// `(inout Int) -> Void`; a closure takes its parameters' from the place that expects it.
func inc(_ x: inout Int) { x += 1 }
func ap(_ f: (inout Int) -> Void) {}
let g = { (x: Int) in print(x) }
let h: (inout Int) -> Void = g
let f1: (inout Int) -> Void = { $0 += 1 }
let f2: (inout Int) -> Void = { (x: inout Int) in x += 1 }
let f3: (inout Int) -> Void = inc
let same: (Int) -> Void = g
func use() { ap { $0 += 1 }; ap(inc) }
