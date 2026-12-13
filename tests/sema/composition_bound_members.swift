// A type parameter constrained by a composition (`<C: P & Q>`, `where C: P & Q`): the members of
// each of its types are its candidates, as of `where C: P, C: Q`.
func a<C: BidirectionalCollection & MutableCollection>(_ c: inout C) {
  let z: String = c.indices.count
}
func b<C: BidirectionalCollection & MutableCollection>(_ c: inout C) -> Int {
  c.swapAt(c.startIndex, c.index(before: c.endIndex))
  return c.indices.count + c.count
}
func c<C>(_ c: C) where C: Collection & Hashable {
  let z: String = c.count
}
func d<C: Collection & Hashable>(_ c: C) -> Int { c.count + c.hashValue }
