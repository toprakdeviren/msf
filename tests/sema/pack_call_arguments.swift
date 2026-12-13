// A parameter pack (`repeat each T`) takes each argument as its own element: arguments of
// different types are no conflict, and a plain parameter of the same function still is.
func k<each T>(_ x: repeat each T) -> Int { 1 }
func m<T, each U>(_ first: T, _ rest: repeat each U) -> Int { 1 }
let a = k(1, "a")
let b = k(1, 2)
let c = k()
let d = m(1, "a", 2.0)
