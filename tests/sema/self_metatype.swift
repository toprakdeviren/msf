class C {
  static func a() -> C.Type { self }
  static func b() { let x: Int = self; _ = x }
  func d() { let t: Int = type(of: self); _ = t }
  static func e() -> Self { self.init() }
  required init() {}
}
struct S {
  static func a() { let x: Int = self; _ = x }
  func b() { let t: Int = type(of: self); _ = t }
  static func c() -> S.Type { self }
}
