// An operator whose operands are each a ternary of literals (`(r ? 1 : 0) | (s ? 2 : 0)`) takes
// its place's type, as one of literals does
func w(_ a: Int32) {}
func f(_ r: Bool, _ s: Bool) { w((r ? 1 : 0) | (s ? 2 : 0)) }
func g(_ r: Bool) -> UInt8 { (r ? 1 : 0) + 2 }
