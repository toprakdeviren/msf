// An instance method named through its type is a function of a value of it: `W.m` is
// `(W) -> (Int) -> Int`; a static one is its own type.
struct W {
  var v: Int
  func m(_ x: Int) -> Int { x + v }
  func z() -> Int { v }
  static func s(_ x: Int) -> Int { x }
}
func f(_ w: W) {
  let g: (W) -> (Int) -> Int = W.m
  let h: (W) -> () -> Int = W.z
  let fs: [(Int) -> Int] = [w].map(W.m)
  let k: (Int) -> Int = W.s
  let bad: (String) -> Int = W.s
  let first = [w].map(W.z)[0]
  let second: Int = first()
  print(g, h, fs, k, bad, second)
}
