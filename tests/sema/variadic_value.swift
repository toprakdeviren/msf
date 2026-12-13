// A variadic parameter's value (`elements: (String, String)...`): an array of it, its element
// known (`for (k, v) in elements`: k a String).
func f(_ elements: (String, String)...) -> [String] {
  var keys: [String] = []; var d: [String: String] = [:]
  for (k, v) in elements { if d[k] == nil { keys.append(k) }; d[k] = v }
  return keys
}
