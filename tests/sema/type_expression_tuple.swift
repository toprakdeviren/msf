func pick(_ a: (Double, Double), _ b: (Double, Double)) -> Bool { a.0 < b.0 }
func f() {
  var cand = [(Double, Double)]()
  cand.append((1.0, 2.0))
  var best: (Double, Double)? = nil
  for t in cand {
    if let b = best { if pick(t, b) { best = t } } else { best = t }
  }
  _ = best
}
func g() {
  let a: String = [(Int, Int)]()
  let b: String = [String: (Int, Int)]()
  let c: String = [(Int, Int)?]()
  let d: String = [Int?]()
  let e: String = [(x: Int, y: String)]()
  let h: String = [(Int)]()
}
