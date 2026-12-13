// `for (n, t) in [(name, VT())]`: the element of a collection literal is the literal's once its
// elements are known, before the body's uses choose (`registry[n]` is not the subscript of a
// Dictionary.Index; `order.append(n)` takes a String).
class VT {}
final class Negate: VT { init(_ on: Bool) {} }
var registry: [String: VT] = [:]
var order: [String] = []
let first = "a"
func install() {
  for (n, t) in [(first, VT() as VT), ("b", Negate(false))] {
    if registry[n] == nil { registry[n] = t; order.append(n) }
  }
}
