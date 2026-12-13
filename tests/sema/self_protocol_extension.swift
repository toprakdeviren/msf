protocol P { init(); var v: Int { get } }
struct S: P { init() {}; var v: Int { 1 } }
extension P {
  func a() -> Self { S() }
  func e() { let x: Int = self; _ = x }
  var g: Self { S() }
  func ok() -> Self { Self() }
}
func one<T>(_ x: T, _ s: String) -> T { s }
struct W<T> { var t: T; var s: String; var w: T { s } }
