// A parameter that declares no name (`_: Int32`, as SDK interfaces write them): its type the one
// written, in the signature too; `abs(_: Int32)` (Darwin) does not take a Double, the generic one
// does.
import Foundation
func q(_: Int32) -> Int32 { 0 }
let d: Double = 1
let s = q(d)
func dx() -> Double { 0 }
func larger(_ a: Double, _ b: Double) -> Double { a }
let wide = larger(abs(dx()), abs(dx()))
