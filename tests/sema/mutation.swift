// What may change (spec/swift/sema `mutable`, `mutation`).
struct P {
  var x = 0
  let y = 0
  var z: Int { 1 }
  var w: Int { get { 1 } set {} }
  mutating func bump() { x += 1 }
  func look() {
    x = 1                     // self is immutable
    bump()                    // mutating member on self
  }
  mutating func ok() {
    x = 1
    bump()
  }
  init() {
    x = 1
  }
}

final class K {
  var x = 0
  let y = 0
  func f() {
    x = 1
    y = 1                     // 'y' is a 'let' constant
  }
}

func values(_ arg: Int, _ io: inout Int) {
  let a = 1
  var b = 2
  a = 3                       // value: let constant
  b = 4
  arg = 5                     // value: let constant
  io = 6
  a += 1                      // mutating operator
  b += 1
  let p = P()
  p.x = 1                     // property: let constant
  p.bump()                    // mutating member
  var q = P()
  q.x = 1
  q.y = 1                     // property: let constant
  q.z = 1                     // get-only
  q.w = 1
  q.bump()
  let k = K()
  k.x = 1
  let later: Int
  later = 1
  for i in 0..<3 { i = 1 }    // let constant
  [1, 2].forEach { $0 = 1 }   // immutable
  let f: (Int) -> Void = { v in v = 1 }   // let constant
  _ = (b, q, f, later)
}
