// `case 0?:` (and `if case 0? = n`) of an optional subject: an optional pattern (`?` of a literal), not an optional
// chain of an Int.
func kind(_ category: Int?) -> Int {
  switch category {
  case nil: return -1
  case 0?: return 0
  case 1?, 2?: return 1
  default: return 2
  }
}
func notOptional(_ n: Int) -> Int? { return n? }
func conditions(_ n: Int?, _ s: String?) -> Int {
  if case 0? = n { return 1 }
  guard case "a"? = s else { return 0 }
  return 2
}
