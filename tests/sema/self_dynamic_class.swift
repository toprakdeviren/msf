// `Self` in a class is dynamic (`converts Return … dynamic "Self" 'class'`): a value made by
// the class's own initializer by its name (`C()`) is no Self; `self`, `Self()` are. In a struct it is.
class C {
  required init() {}
  func a() -> Self { return C() }
  func b() -> Self { return self }
  func c() -> Self { return Self() }
  func d() -> Self { return type(of: self).init() }
}
struct S {
  func a() -> Self { return S() }
  func b() -> Self { return self }
}
final class F { func a() -> Self { return F() } }
