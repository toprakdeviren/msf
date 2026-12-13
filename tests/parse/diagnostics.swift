// what swiftc's parser reports while it builds the tree (`report`, `diag` in swift/parser);
// the expected lines at the end of diagnostics.tree are swiftc's own
struct E {}
func f() {
  public extension E {}
  import Swift
  infix operator <<<
  let c = { extension E {} }
}
struct O {
  extension E {}
  var a: Int { get }
  var $b: Int = 0
  deinit
}
protocol P { var x: Int { get set } }
let g: (x: Int) -> Int = { $0 }
let h: (_ x: Int) -> Int = { $0 }
let t: (x: Int, y: Int) = (1, 2)
let u: (inout x: Int) -> Void = { _ in }
func m(inout y: Int) {}
func n(Int) {}
