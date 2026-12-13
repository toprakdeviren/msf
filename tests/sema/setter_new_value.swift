// `newValue` in a setter: of the declaration the accessor is part of (`typed declared`: the
// property's type, a subscript's result); `guard let v = newValue` a String, whatever its uses.
func valid(_ s: String) -> Bool { !s.isEmpty }
struct C {
  var h: String? = nil
  var host: String? {
    get { h }
    set {
      guard let v = newValue else { h = nil; return }
      precondition(valid(v), "bad")
      h = v
    }
  }
  subscript(i: Int) -> Int { get { i } set { h = String(newValue + 1) } }
}
