// Two candidates alike but for their results: `f(t).0` takes the one whose result is a tuple;
// a type's own member alias (`typealias Digest = A1` in H1) is not the protocol `Digest`.
struct V { var x = 0.0 }
struct K {
  func on(_ t: Double) -> (V, V) { (V(), V()) }
  func on(_ t: Double) -> V { return on(t).0 }
}
public protocol Digest: Sequence where Self.Element == UInt8 {}
public protocol HashFunction { associatedtype Digest; func finalize() -> Self.Digest }
public struct A1: Digest { init(_ b: [UInt8]) {}; public func makeIterator() -> Array<UInt8>.Iterator { [].makeIterator() } }
public struct A2: Digest { init(_ b: [UInt8]) {}; public func makeIterator() -> Array<UInt8>.Iterator { [].makeIterator() } }
public struct H1: HashFunction { public typealias Digest = A1; public func finalize() -> A1 { return A1([]) } }
public struct H2: HashFunction { public typealias Digest = A2; public func finalize() -> A2 { return A2([]) } }
