// Of several `dynamicMember` subscripts taking key paths of other roots, the one whose root has the
// member (`l.y`: B's)
struct A { let x: Int }
struct B { let y: String }
@dynamicMemberLookup struct L {
  subscript<T>(dynamicMember k: KeyPath<A, T>) -> T { fatalError() }
  subscript<T>(dynamicMember k: KeyPath<B, T>) -> T { fatalError() }
}
func f(_ l: L) -> String { l.y }
func g(_ l: L) -> Int { l.x }
