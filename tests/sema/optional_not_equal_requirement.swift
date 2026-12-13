// `a != b` of optionals whose wrapped type is no Equatable: the `!=` every Equatable has
// (`Self, Self`) is there only where Optional's Wrapped is, and the one of a RawRepresentable
// type's `T: Equatable, T: RawRepresentable` fits neither: all of a type parameter's constraints
// are looked at, not one.
class K {}
struct P {}
struct Q: Equatable {}
enum Color: String { case red }
func f(_ a: K?, _ b: K?, _ p: P?, _ p2: P?, _ q: Q?, _ q2: Q?, _ i: Int?, _ c: Color?, _ d: Color?) {
  _ = a != b
  _ = p != p2
  _ = q != q2
  _ = q != Q()
  _ = a != nil
  _ = nil != p
  _ = i != 1
  _ = c != d
  _ = c != .red
}
