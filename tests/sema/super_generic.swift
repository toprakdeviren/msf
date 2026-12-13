class A<T> { var v: T; init(v: T) { self.v = v }; func f() -> T { v } }
class B: A<Int> { func h() -> String { super.f() } }
class C<U>: A<[U]> { func h() -> [U] { super.f() } }
