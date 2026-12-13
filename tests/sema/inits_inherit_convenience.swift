// a subclass that overrides only some designated initializers inherits no convenience one either
class A { init(_ v: Int) {}; init(name: String) {}; convenience init(two v: Int) { self.init(v) } }
class B1: A { override init(_ v: Int) { super.init(v) } }               // overrides one of two designated
class B2: A { override init(_ v: Int) { super.init(v) }; override init(name: String) { super.init(name: name) } }
class B3: A { convenience init(three: Int) { self.init(two: three) } }  // inherits all
class B4: B2 { var k = 0 }
class B5: B2 { override init(_ v: Int) { super.init(v) } }
class B6: A { var k: Int; override init(_ v: Int) { k = 0; super.init(v) }; override init(name: String) { k = 1; super.init(name: name) } }
func f() {
  _ = B1(two: 1)
  _ = B2(two: 1)
  _ = B3(two: 1)
  _ = B3(3)
  _ = B4(two: 1)
  _ = B5(two: 1)
  _ = B6(two: 1)
  _ = B1(1)
}
