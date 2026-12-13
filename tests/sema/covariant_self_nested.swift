class C {
    func a() -> Self { self }
    func b() -> Self? { self }
    func b2() -> Self! { self }
    func b3() -> (Self)? { self }
    func b4() -> Optional<Self> { self }
    func c() -> () -> Self { { self } }
    func d() -> [Self] { [] }
    func e() -> (Self, Int) { (self, 1) }
    func f() -> Self?? { self }
    func g() -> Self.Type { type(of: self) }
    func outer() {
        func inner() -> () -> Self { { self } }
        _ = inner
    }
}

extension C {
    func ext() -> () -> Self { { self } }
}

actor A {
    func a() -> () -> Self { { self } }
}

struct S {
    func c() -> () -> Self { { self } }
}
