// `a == b` of optionals whose wrapped type is no Equatable: Optional's `==` is there only where
// its Wrapped is, so no candidate takes them.
class K {}
struct P {}
struct Q: Equatable {}
func f(_ a: K?, _ b: K?, _ p: P?, _ p2: P?, _ q: Q?, _ q2: Q?, _ i: Int?) {
  _ = a == b
  _ = p == p2
  _ = q == q2
  _ = q == Q()
  _ = a == nil
  _ = nil != p
  _ = i == 1
}
