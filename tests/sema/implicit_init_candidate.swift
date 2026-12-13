// the implicit memberwise initializer is a candidate beside an extension's of the same labels:
// `P(x: "s")` is the extension's `init(x: String)` (no conversion to Int reported)
struct P { var x: Int }
extension P { init(x: String) { self.x = 0 } }
let a = P(x: "s")
let b = P(x: 1)
_ = (a, b)
