// `x?.a`, `if let y = x`, `guard let` of a value of no optional type; a binding pattern
// (`case let z?`) is none of them
struct S { var a = 1 }
func f(x: S, i: Int, o: Int?) {
  _ = x?.a
  if let y = i { _ = y }
  guard let z = i else { return }
  _ = z
  if case let w? = o { _ = w }
}
