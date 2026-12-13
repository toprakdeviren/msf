// a literal argument: the candidate where it is of its own type (`f(1)`: f(Int), not the first)
func f(_ x: Double) -> Double { x }
func f(_ x: Int) -> Int { x }
func g() {
  _ = f(1).nothing
  _ = f(1.5).nothing
}
