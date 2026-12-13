struct P { var flag: Int }
struct B<T> {}
func n() -> Int { 1 }
func t(_ s: String?) {}
func r() -> String? { n() }
func r2() -> String?? { return n() }
func a() { var s: String? = nil; s = n(); t(n()); _ = s }
func l() { let s: String? = 1; let w: String? = Optional(n()); _ = (s, w) }
func g(_ b: B<Int>) { let x: B<String>? = b; _ = x }
func k() { let z: Int? = \P.flag; _ = z }
