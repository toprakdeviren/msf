// a mismatch of plain values is reported: a tuple of them (`(a: Int, b: Int)` where `(x: Int,
// y: Int)` is); `!` of no optional: a type parameter's too (C is no optional in its body)
let t: (x: Int, y: Int) = (a: 1, b: 2)
func g<C: Comparable>(c: C, i: Int) {
  _ = c!
  _ = i!
}
