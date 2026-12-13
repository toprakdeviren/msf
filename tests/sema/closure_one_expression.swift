func run(_ f: () -> Int) {}
func runVoid(_ f: () -> Void) {}
class C {
  func d() { let f: () -> Self = { C() }; _ = f }
}
struct S { func a() -> () -> Self { { S() } } }
func e(_ xs: [Int]) {
  run { "s" }
  run { return "s" }
  let f: () -> Int = { "s" }
  let g: () -> Int = { return "s" }
  runVoid { 1 + 1 }
  _ = xs.map { $0 + 1 }
  _ = (f, g)
}
