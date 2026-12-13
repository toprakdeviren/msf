enum E: Error { case x }
let g = { (x: Int) in print(x) }
let k = { (x: Int, y: [String: Int]) throws(E) -> Int in x }
let h = { [g] () in g(1) }
let m = { x in x + 1 }
let w: Int = g
let g2 = { (x: Int) in print(x) }
let h2: (inout Int) -> Void = g2
let m2: (inout Int) -> Void = { (x: Int) in print(x) }
enum E2: Error { case y }
func t() {
  let k = { (x: Int) throws(E) -> Int in x }
  let k3: (Int) throws(E2) -> Int = k
  _ = k3
}
