// Less-accessible types in signatures: explicit level, protocol, enum case, private(set)
private struct P {}
struct I {}
struct S { public func m(_ p: P) {} ; public func m2(_ i: I) {} }
private struct O { public func m(_ p: P) {} ; func m3(_ p: P) {} }
public struct U { internal func m(_ p: P) {} ; var x: P? ; public var y: I? }
public class K { public func a(_ p: P, _ i: I) -> I { I() } }
public func many(_ x: I, _ y: P) {}
fileprivate func fp(_ p: P) {}
private func pp(_ p: P) {}
public struct G<T> {}
public func gen(_ g: G<I>) {}
public func opt(_ g: I?) {}
public func tup(_ g: (I, Int)) {}
public func thr() throws(Err) {}
struct Err: Error {}
public func res() -> I.Type { I.self }
public protocol PQ2 { func q(_ i: I); var v: I { get }; init(i: I); subscript(i: I) -> Int { get } }
enum E2 { case a(P), b(x: Int, y: I) }
public struct Q3 { private(set) public var z: I }
public struct Q4 { public private(set) var z: P? }
