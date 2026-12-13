// An instance method named through its type (`W.m`) is a function of a value of the type; where that
// does not fit its place, swiftc says the member is of an instance (at the type's start), and the
// member's own type goes to the place on its own.
struct W { func m(_ x: Int) -> Int { x }; func z() -> Int { 1 }; static func s(_ x: Int) -> Int { x } }
let own: (Int) -> Int = W.m
let wrongPart: (W) -> (String) -> Int = W.m
let wrongResult: (W) -> (Int) -> String = W.m
let fewer: (Int) -> Int = W.z
let notFunction: (W) -> Int = W.m
let onlyParameter: (Int) -> (Int) -> Int = W.m
let curried: (W) -> (Int) -> Int = W.m
let fits: (Int) -> Int = W.s
let sameType: (W) -> () -> Int = W.z
let mapped = [W()].map(W.z)
// a method that writes no result is `-> ()`, the place's `Void` its alias: no mismatch
struct V { func go(_ x: Int) {} }
func apply(_ f: (V) -> (Int) -> Void) {}
apply(V.go)
let voidFits: (V) -> (Int) -> Void = V.go
