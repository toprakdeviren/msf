enum E: Error { case x }
let t = ((Int) -> Int).self
let u: (_ a: Int, [String: Int]) -> Int = { _, _ in 1 }
let v = u
let w: Int = v
let x: Int = t
let k: (inout Int) throws(E) -> Void = { _ in }
let y = k
let z = u(1, [:])
let t2 = Int.self
let x2: Int = t2
let y2: Int = Int.self
struct S {}
let z2: Int = S.self
