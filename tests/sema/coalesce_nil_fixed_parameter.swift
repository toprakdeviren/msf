// `a.first ?? nil`: the first argument fixes T (`O?`), so `nil` is known to go where T is.
class O {}
class Base {}
class Derived: Base {}
func cmp(_ o: O) -> Int { 0 }
func f(_ a: [O?]) -> Int {
  if let o = a.first ?? nil { return cmp(o) }
  return 0
}
func g(_ d: Derived?, _ b: Base) -> Base { d ?? b }
func h(_ x: Int?, _ y: Int?) -> Int? { x ?? y }
func k(_ x: Int?) -> Int { x ?? 0 }
func m(_ a: [String?]) -> String { a.first.flatMap { $0 } ?? "" }
