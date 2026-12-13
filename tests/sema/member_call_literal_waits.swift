// A literal argument of a member called on a value not known yet (`toks[0]`, toks of a choice
// made late: `map(String.init)`) keeps its default until the member's parameter is known:
// `firstIndex(of: "/")` of a String takes a Character, not the literal's default String.
func stem(_ s: String) -> String {
  let toks = s.split(separator: " ").map(String.init)
  if let slash = toks[0].firstIndex(of: "/") { return String(toks[0][..<slash]) }
  return toks[0]
}
