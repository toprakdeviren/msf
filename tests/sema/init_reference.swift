// A type's initializers as a value, not called (`P.init`): of the place's function type.
// Several alike (`map(String.init)` before swiftc's ranking of them): not known, no diagnostic.
struct P { var x: Int; init(x: Int) { self.x = x } }
let make: (Int) -> P = P.init
let p = make(1)
let name: (Int) -> String = String.init
let parts = "a b".split(separator: " ").map(String.init)
func use(_ s: String) -> Int { s.count }
let n: Int = use(name(3)) + p.x + parts.count
