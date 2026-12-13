class Base { func f() -> Int { 1 }; var p: Int { 2 } }
class Sub: Base { func g() -> Int { f() + p } }
let x = Sub().f()
class A { init() {}; convenience init(y: Int) { self.init() } }
class B: A { var k = 0; func h() -> Self { k = 1; return self } }
class G<T> { var v: Int = 0 }
class H: G<String> { func i() -> Int { v } }
func j<T: Base>(_ t: T) -> Int { t.f() }
func m(_ s: Sub) -> Base { s }
