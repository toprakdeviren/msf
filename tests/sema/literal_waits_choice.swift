// A literal with a value not known yet in one type parameter (`max(x ?? 0, 1)`, `max(0, max(a[0],
// a[1]))`): the literal's default waits for that value (here Double, Float), not Int first.
func num(_ v: Any?) -> Double? { nil }
func pair(_ b: Double, _ c: Double) -> [Double] { [b, c] }
func clamp(_ v: Any?) -> [Double] { let cb = min(max(num(v) ?? 0, 0), 1); return pair(cb, cb) }
func height(_ v: Any?) -> Int {
  let given = num(v) ?? 100
  let h = Swift.min(Swift.max(given.isNaN ? 1 : given, 1), 200)
  return Int(h.rounded(.up))
}
func lum(_ bl: [Float]) -> Float {
  let top = max(0, max(max(bl[0], bl[1]), bl[2]))
  return top.squareRoot()
}
