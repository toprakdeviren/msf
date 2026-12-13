func f(_ r: Bool, _ neg: Bool) {
  var x: UInt = 0
  x |= r ? 0x200000 : 0x400000
  _ = x | (r ? 1 : 2)
  let d = (neg ? -1 : 1) * Double.infinity
  _ = d
}
