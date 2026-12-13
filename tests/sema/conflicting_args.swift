func f<T>(_ a: T, _ b: T) {}
let i = 1
let d = 2.0
f(i, d)
f(i, "s")
func g<T: Equatable>(_ a: T, _ b: T) -> Bool { a == b }
let s = "x"
let r = g(i, s)
f(d, 1)
func h<T, U>(_ a: T, _ b: U) {}
h(i, d)
import Foundation
let c: CGFloat = 1
f(c, d)
f(i, 2.5)
