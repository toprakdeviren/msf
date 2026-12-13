// A type written after its module's name (`Swift.Range`) is that module's own: not a nested type
// of the name around it (`PX.Range`), nor the declaration's parameter named so (`Range: PE`).
public protocol PE { associatedtype Output; func evaluate() -> Output }
public enum PX {
  public struct Range<L: PE, U: PE>: PE { public func evaluate() -> Int { 0 } }
  public struct Sub<Wrapped: PE, Range: PE>: PE
  where Wrapped.Output: Collection, Range.Output == Swift.Range<Wrapped.Output.Index> {
    public let wrapped: Wrapped
    public let range: Range
    public func evaluate() -> Wrapped.Output.SubSequence {
      let c = wrapped.evaluate()
      let r = range.evaluate()
      guard r.lowerBound >= c.startIndex && r.upperBound <= c.endIndex else { return c[c.startIndex..<c.startIndex] }
      return c[r]
    }
  }
}
