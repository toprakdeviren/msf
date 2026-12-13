// The rules' optional type written with its argument (`Optional(x)`'s `Optional<UInt8>`): one
// optional of it, unified with `UInt8?` and unwrapped by a binding (`let ch = Optional(…)`: a UInt8).
func back(_ text: [UInt8], _ last: Int) -> Int {
  var s = text.count
  while s > last, let ch = Optional(text[s - 1]), ch == 46 { s -= 1 }
  let o: UInt8? = Optional(text[0])
  return s + Int(o ?? 0)
}
