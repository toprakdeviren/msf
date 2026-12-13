// `&x` where a pointer is: a pointer of x's type, its mismatch reported as one (`&v` of an Int
// where `UnsafeMutablePointer<Int32>` is); an array's, a pointer of its element (`elements`)
func mp(_ p: UnsafeMutablePointer<Int32>) {}
func cp(_ p: UnsafePointer<Int32>) {}
func t() {
  var v = 1
  mp(&v)
  var a: [Int32] = [1, 2]
  mp(&a)
  cp(&a)
}
