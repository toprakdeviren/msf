// A closure of statements whose head writes its result (`raw -> Int32 in`): of that type, not
// of the place it goes into.
func rd(_ h: Int32, _ p: UnsafeMutableRawPointer, _ n: Int32) -> Int32 { 0 }
func readAll(_ h: Int32) -> Int {
  var buf = [UInt8](repeating: 0, count: 16)
  let cap = Int32(buf.count)
  var total = 0
  while true {
    let r = buf.withUnsafeMutableBytes { raw -> Int32 in
      guard let p = raw.baseAddress else { return -15 }
      return rd(h, p, cap)
    }
    if r <= 0 { break }
    total += Int(r)
  }
  return total
}
