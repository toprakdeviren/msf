// a method, a property or a subscript of a class that matches one of its superclass's (the name, the
// parameters and the type) says `override`; not one that differs, is `private` or `static`, or is in an extension
class A { func f() {}; var v: Int { 1 }; func g(x: Int) {}; subscript(i: Int) -> Int { 1 }
  func h(_ a: Int) {}; func h(_ a: String) {}; func gen<T: Equatable>(_ t: T) {}; fileprivate func fp() {}
  private func hidden() {}; class func make() {}; var stored: Int = 0; func run() -> Int { 1 } }
class B: A { func f() {}; var v: Int { 2 }; func g(x: Int) {}; subscript(i: Int) -> Int { 2 }
  func h(_ a: Int) {}; func h(_ a: String) {}; func gen<T: Equatable>(_ t: T) {}; func fp() {}
  func hidden() {}; class func make() {}; func run() -> Int { 2 } }
class C: A { func g(y: Int) {}; func h(_ a: Double) {}; func run() -> String { "" }; var other: Int { 1 }
  func g(x: String) {}; func fp(_ x: Int) {}; override func f() {}; override var v: Int { 3 } }
class D: B { func f() {}; override func g(x: Int) {}; public override func h(_ a: Int) {} }
class E: A { override func f() {}; final override var v: Int { 1 }; override public func g(x: Int) {} }
extension A { func ex() {} }
class F: A { func ex2() {}; func nested() { func f() {} } }
struct S { func f() {} }
final class G { func f() {} }
class H: B { override func f() {}; var v2: Int { 1 } }
