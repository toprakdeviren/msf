// A declaration's array literal of a literal first and a Float after: the known element decides
// the elements' type before the literal's default does (`[0, ca]` is a [Float], not "heterogeneous").
// `var v` (a declaration's value) and `let` alike; the not known Any-ones stay reported.
struct Ext { var w: Float; var h: Float }
func spans(_ ex: Ext, _ ca: Float, _ sa: Float) -> Float {
  let pr = [0, ex.w * ca, ex.h * sa, ex.w * ca + ex.h * sa]
  let mn = pr.min() ?? 0, mx = pr.max() ?? 0
  var v = [1, 2, ca]
  v.append(sa)
  return (mx - mn).squareRoot() + v[0]
}
func mixed(_ s: String) -> Int {
  let m = [0, s]
  return m.count
}
