// The element of a declaration's value made by a choice (`let u = Array(s.utf16)`): known once
// that choice is (UInt16: UTF16View's `Element`, an alias, not a type of its own); the cases
// match it.
func escape(_ s: String) -> [UInt16] {
  let u = Array(s.utf16)
  var o = [UInt16]()
  for c in u {
    switch c {
    case 0: break
    case 0x22: o += [0x5C, 0x22]
    case 0x80...: o += [0x5C, 0x55]
    default: o.append(c)
    }
  }
  return o
}
