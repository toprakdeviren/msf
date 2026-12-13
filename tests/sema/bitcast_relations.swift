class A {}
class B: A {}
class C: B {}
class G<T> {}
class H<T>: G<T> {}
protocol P: AnyObject {}
final class F: P {}
struct S {}
func t<X: A>(_ x: X, _ g: G<Int>, _ p: any P, _ o: AnyObject) {
  _ = unsafeBitCast(A(), to: C.self)
  _ = unsafeBitCast(A(), to: A.self)
  _ = unsafeBitCast(C(), to: A.self)
  _ = unsafeBitCast(g, to: H<String>.self)
  _ = unsafeBitCast(p, to: F.self)
  _ = unsafeBitCast(o, to: F.self)
  _ = unsafeBitCast(x, to: B.self)
  _ = unsafeBitCast(1, to: Int.self)
  _ = unsafeBitCast(S(), to: S.self)
}
