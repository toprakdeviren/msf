// The branches of `c ? a : b` have the type every branch converts to: an optional one when a
// branch is nil or an optional (`c ? x : nil` is an Int?), not the first branch's.
func f(_ x: Int, _ o: Int?, _ c: Bool) {
  let t = c ? x : nil
  let u = c ? x : o
  let w = c ? [1] : nil
  let a: Int = t
  let b: Int = u
  let d: Int = w
  let ok: Int? = c ? x : nil
  let ok2: Any = c ? x : 2
  let ok3 = c ? x : 2
  let n: Int = ok3
  print(a, b, d, ok, ok2, n)
}
