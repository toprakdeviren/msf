// a name a pattern binds is of its pattern's place, not told by a later use: `case let z? = v`
// (v: Int?) makes z an Int, `z??` of an Int?? too
func f(v: Int?, w: Int??) {
  if case let z? = v { let s: String = z; _ = s }
  if case let y?? = w { let t: String = y; _ = t }
}
