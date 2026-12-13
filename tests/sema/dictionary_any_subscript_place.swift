// A collection literal assigned through a subscript not chosen yet (`a["k"] = [...]`, a an
// `[String: Any]`): the subscript's result (`Any?`) is its place, not its first element's type.
// Mixed values, a literal's or an initializer's, go into Any; no diagnostic.
struct Odd {}
func f() {
  var a: [String: Any] = [:]
  a["k"] = ["c": "N", "d": Odd()]
  a["j"] = ["c": "N", "d": 1]
  _ = a
}
