// each statement is solved alone: a declaration's type is its own value's, not told by what a
// later use converts to (`let a = f(1)`: f(Int), not the f a String would take)
func f(_ x: Int) -> Int { x }
func f(_ x: Double) -> Double { x }
func g() {
  let a = f(1)
  let s: String = a
  let b = 1
  let d: Double = b
  _ = (s, d)
}
