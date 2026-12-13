// `Index` of a protocol's extension (bare, `Self.Index`, or of a refinement that restates
// `associatedtype Index`) keeps the constraint `Collection` declares (`Comparable`): `!=`, `<`
// and `==` of two of them take one candidate, not a tie (a guess whose diagnostic is not given).
extension Collection {
  func a(_ x: Index, _ y: Index) -> Int { let n: Int = x != y; return n }
  func b(_ x: Index, _ y: Index) -> String { let s: String = x < y; return s }
}
extension MutableCollection where Self: BidirectionalCollection {
  mutating func c(_ x: Index, _ y: Index) -> Int { let n: Int = x == y; return n }
  func d(_ x: Self.Index, _ y: Self.Index) -> Int { let n: Int = x != y; return n }
}
// `Base: Sequence`, an extension `where Base: Collection`: `Base.Index` is Collection's.
struct Wrap<Base: Sequence> { let base: Base }
extension Wrap where Base: Collection {
  struct Key: Comparable {
    let inner: Base.Index
    static func == (lhs: Key, rhs: Key) -> Bool { let n: Int = lhs.inner == rhs.inner; return n == 0 }
    static func < (lhs: Key, rhs: Key) -> Bool { lhs.inner < rhs.inner }
  }
}
// Inside the extension, Self meets what it requires: its members are seen by their bare names.
protocol Needs { func need() -> Int }
protocol Gives { func give() -> Int }
extension Gives where Self: Needs { func both() -> Int { give() + need() } }
extension Sequence where Self: Collection { func twice() -> Int { count + underestimatedCount } }
