// A closure's parameter its body declares again (`{ a in var a = a; f(&a) }`): past the
// declaration, `a` is the body's variable
import Foundation
func run(_ f: (UnsafeMutablePointer<Decimal>, Decimal, Decimal) -> Int) -> Int { 0 }
func op(_ r: UnsafeMutablePointer<Decimal>, _ a: UnsafePointer<Decimal>, _ b: UnsafePointer<Decimal>) -> Int { 0 }
func t1() -> Int { run { res, a, b in
  var a = a, b = b
  return op(res, &a, &b) } }
func t4() -> Int { run { res, a, b in var c = a, d = b; return op(res, &c, &d) } }
func t5() -> Int { run { res, a, b in var a = a; let b = b; return op(res, &a, [b]) } }
