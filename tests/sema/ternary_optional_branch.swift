func rd(_ n: String) -> [Double]? { nil }
func ri(_ n: String) -> Int? { nil }
func f(_ name: String) {
  guard let a = name == "x" ? rd(name) : [Double]() else { return }
  guard let b = name == "x" ? [Double]() : rd(name) else { return }
  guard let c = name == "x" ? 1 : ri(name) else { return }
  guard let d = name == "x" ? ri(name) : 1 else { return }
  _ = (a, b, c, d)
}
