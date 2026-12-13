// of two names of one type parameter, the one swiftc shows
extension BidirectionalCollection where Element: Equatable {
  func find<N: BidirectionalCollection>(_ needle: N) where N.Element == Element {
    let a: Int = self[startIndex]
    let b: Int = needle[needle.startIndex]
    _ = (a, b)
  }
}
protocol PE { associatedtype Output }
struct Sub<Wrapped: PE, Index: PE> where Wrapped.Output: Collection, Index.Output == Wrapped.Output.Index {
  func f(_ i: Wrapped.Output.Index) { let k: Int = i; _ = k }
}
func g<A: Sequence, B: Sequence>(_ b: B, _ x: B.Element) where A.Element == B.Element { let y: Int = x; _ = y }
