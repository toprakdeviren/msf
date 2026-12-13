// flatMap of a closure that returns an optional: the deprecated `flatMap` (swiftc warns), whether
// the closure writes its result, is a function value, or leaves it to its body
let a: [Int] = [1]
let e = a.flatMap { x in x > 0 ? x : nil }
let f = a.flatMap { (x: Int) -> Int? in x }
let g = a.flatMap { $0 > 0 ? $0 : nil }
func k(_ x: Int) -> Int? { x }
let h = a.flatMap(k)
let ok = a.flatMap { x -> [Int] in [x] }
