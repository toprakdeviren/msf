// `AS(w)`, w a `String(…)` not chosen yet: the candidate that leaves no default out is not
// chosen for that while its argument is not known (`rank … omitted`: of arguments all known)
func use(_ ch: [Character], _ i: Int, _ j: Int) -> AS {
  let w = String(ch[i..<j])
  var a = AS(w)
  a = AS(String(ch[0]))
  return a
}
