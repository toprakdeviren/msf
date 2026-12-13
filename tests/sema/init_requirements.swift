protocol P { init(x: Int) }
struct S: P {}
struct T: P { init(x: Int) {} }
struct M: P { var x: Int }
struct N: P { var x: Int; var y = 0 }
struct O {}
extension O: P { init(x: Int) {} }
protocol E { init() }
struct A: E { var a = 1 }
struct B: E { var a: Int }
struct C: Decodable { var a: Int }
protocol F { init?(s: String) }
struct G: F { init(s: String) {} }
struct H: P { let x: Int; init(y: Int) { x = y } }
protocol Q { init(z: Int) }
extension Q { init(z: Int) { fatalError() } }
struct Z: Q {}
protocol P3 { init(x: Int) }
protocol R2: P3 {}
extension R2 { init(x: Int) { fatalError() } }
struct W: R2 {}
