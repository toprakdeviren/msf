func smooth(_ x: Float) -> Float { x }
func mix(_ a: Float, _ b: Float, _ t: Float) -> Float { a }
func g(_ u: Float) {
  let sm = smooth
  var c: Float = 0
  c = 2 * sm(u) + 1
  let d: Float = 2 * sm(u) + 1
  let e: Float = 2 + sm(u) + 1
  let m = mix(2.3, mix(2, 1.25, sm(u)), 0.5)
  let bad = sm("a")
  _ = (c, d, e, m, bad)
}
