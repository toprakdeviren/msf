class A { func f() -> Int { 1 } }
class B: A { override func f() -> Int { super.f() } }
class C: A { func g() -> String { super.f() } }
