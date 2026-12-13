class C {
  var s: Self { self }
  var t: Self { C() }
  var u: Self { return C() }
  subscript(i: Int) -> Self { C() }
}
final class F { var t: Self { F() } }
struct S { var s: Self { self }; var t: Self { S() } }
protocol P {}
extension P { var p: Self { self } }
struct T {
  subscript(i: Int) -> Int { "s" }
  subscript(j: String) -> Int { return "s" }
  subscript(k: Double) -> Int { Int(k) }
}
