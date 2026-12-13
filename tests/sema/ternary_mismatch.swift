// The branches of `c ? a : b` that have no type they all convert to: reported at the first one.
func f(_ x: Int, _ d: Double, _ c: Bool) {
  let v = c ? x : 1.5
  let w = c ? 1.5 : x
  let s = c ? "s" : x
  let t = c ? x : "s"
  let ok1 = c ? x : 1
  let ok2 = c ? 1 : d
  let ok3: Double = c ? 1 : 2
  let ok4 = c ? x : nil
  print(v, w, s, t, ok1, ok2, ok3, ok4)
}
