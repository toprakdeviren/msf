// An operator whose operand is a literal not known yet, its result expected to be a String
// (`out = "-0" + out.dropFirst()`): the String's operators are candidates too, on a String
// (RangeReplaceableCollection's `+` with Self a String, beside the one on Substring).
func f(_ s: String) -> String {
  var out = s
  if out.hasPrefix("-.") { out = "-0" + out.dropFirst() }
  return out
}
