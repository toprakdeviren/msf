func mp(_ p: UnsafeMutablePointer<Int32>) {}
func rp(_ p: UnsafeMutableRawPointer) {}
func ip(_ p: UnsafePointer<Int32>) {}
func use() {
  var v: Int64 = 0; mp(&v)
  var w: Int32 = 0; mp(&w); rp(&v); ip(&w)
  var a = [Int32(1)]; mp(&a)
}
