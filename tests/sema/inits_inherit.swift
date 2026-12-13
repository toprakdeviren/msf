// A class with its own designated init does not inherit superclass inits; missing required init is reported after the last member
class Base<T> { let v: T; init(_ v: T) { self.v = v }; convenience init(two v: T) { self.init(v) } }
class Mid<T>: Base<T> { var count = 0 }
class Own: Base<Int> { var x: Int; init() { x = 1; super.init(0) } }
class All: Base<Int> { override init(_ v: Int) { super.init(v) } }
func use() {
  let a = Own(5)
  let b = Mid(two: 3)
  let c = All(two: 4)
  let d = Own(two: 1)
  _ = (a, b, c, d)
}
class RB { required init() {} }
class RD: RB { var k = 1
  init(k: Int) { self.k = k; super.init() } }
let rr = 1
