// What a subscript and an inout argument write (spec/swift/sema `writes passed`, `subscripted`).
func f(_ x: inout Int) {}
struct P { var x = 0; let y = 0; var z: Int { 1 }; var arr = [1]
  subscript(i: Int) -> Int { get { 1 } set {} }
  func look(i: Int) {
    arr[0] = 1                // self is immutable
    f(&x)
    f(&i)
  } }
final class K { var a = [1]; let la = [1]; subscript(i: Int) -> Int { get { 1 } set {} } }
func t(p: P, k: K, ip: UnsafeMutablePointer<Int>, io: inout [Int]) {
  p[0] = 1                    // value type: writes p
  p.arr[0] = 1
  p.arr[0] += 1
  p.arr[0].negate()
  f(&p.y)
  f(&p.z)
  f(&p.arr[0])
  k[0] = 1                    // class: no write of k
  k.a[0] = 1
  k.la[0] = 1                 // 'la' is a 'let' constant
  ip[0] = 1                   // nonmutating set
  io[0] = 1
  f(&io[0])
  let a = [[1]]
  a[0][0] = 1
  let d = [1: 2]
  d[1] = 3
  var m = [[1]]
  m[0][0] = 1
  f(&m[0][0])
  let q = 1
  f(&q)
  swap(&m[0], &m[0])
}
