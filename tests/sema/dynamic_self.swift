class C { func a() -> Self { return C() }
 func b() -> Self { return self } }
struct D { func a() -> Self { return D() } }
final class F { func a() -> Self { return F() } }
