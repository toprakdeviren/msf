// `Name.negate` from another file: a Name, its rawValue a String (not known, `registry[key]`
// was the subscript of a Dictionary.Index).
var registry: [String: Int] = [:]
var order: [String] = []
func install() {
  for key in [Name.negate.rawValue] {
    if registry[key] == nil { registry[key] = 1; order.append(key) }
  }
}
