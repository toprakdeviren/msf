// A candidate not available where it is used loses to one that is (swiftc: SK_Unavailable)
@available(macOS 99, *)
extension Int { func g() -> Int { 1 } }
extension BinaryInteger { func g() -> Int { 2 } }
func h(_ i: Int) -> Int { i.g() }
protocol P {}
extension P { var v: Int { 0 } }
struct S: P { @available(macOS 99, *) var v: Int { 1 } }
func k(_ s: S) -> Int { s.v }
func m(_ s: S) -> Int {
  if #available(macOS 99, *) { return s.v }
  return 0
}
@available(macOS 99, *)
extension Int { func only() -> Int { 1 } }
func n(_ i: Int) -> Int { i.only() }
// In a pattern a case is not checked (swiftc checks only an `is` pattern's type); in `where` it is
enum Kind {
  case old
  @available(macOS 99, *) case new
}
@available(macOS 99, *)
func fresh(_ k: Kind) -> Bool { true }
func p(_ k: Kind) -> Int {
  switch k {
  case .new: return 1
  case .old where fresh(k): return 2
  default: break
  }
  if case .new = k { return 3 }
  for case .new in [k] {}
  return 0
}
