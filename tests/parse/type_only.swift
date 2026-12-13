// declarations only a type has, outside one; a , left out between parameters; a module
// selector with no name after it: swiftc parser diagnostics, line and column
init(a: Int) {}
deinit {}
subscript(i: Int) -> Int { 1 }
static var a = 1
class func f() {}
static func g() {}
class var b: Int { 1 }
func h() {
  init() {}
  deinit {}
  static let c = 1
  subscript(i: Int) -> Int { 1 }
}
associatedtype T
final class C {}
private static var d = 1
static subscript(i: Int) -> Int { 1 }
let e = { init() {} }
func f(a: Int b: Int, c: Int) -> Int { return a }
let x = g(a: 1, b:: 2)
let y = Swift::
func h(a: Int b: Int c: Int) {}
func k(a: Int b: (Int, Int), c: Int) {}
init(a: Int b: Int) {}
