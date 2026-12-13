// An operator on a type parameter's member: its candidates from the associated type's
// constraint (`Index: Comparable`) and from the requirements around (`where V.Scalar: P`);
// a protocol's own requirement (`Element == WrappedElement?`) builds the member's type.
func f<C: Collection>(_ c: C) -> Range<C.Index> { c.startIndex..<c.endIndex }
protocol P: BinaryFloatingPoint {}
func g<V: SIMD>(_ x: V) -> V.Scalar where V.Scalar: P { var s = x[0]; s = s + x[1]; return s }
func h<V: SIMD>(_ x: V) -> V.Scalar where V.Scalar: BinaryFloatingPoint { x[0] * x[1] }
func k<T: P>(_ x: T) -> T { x - x }
public protocol CP<Element>: BidirectionalCollection { var name: String { get } }
public protocol OCP<WrappedElement>: CP {
  associatedtype WrappedElement where Self.Element == Self.WrappedElement?
}
func m<L: OCP>(_ lhs: L) -> Int {
  var l = lhs.makeIterator()
  var n = 0
  while let a = l.next() { if let x = a { _ = x; n += 1 } }
  return n
}
extension Sequence where Element == String {
  func first2() -> Int { let items = Array(self); let n: Int = items[0]; return n }
}
