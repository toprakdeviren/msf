// access in a signature: of two types alike, the first one's (swiftc: the first entity; params, thrown, result)
private struct P {}
fileprivate struct F {}
public func g(_ a: F) -> P { P() }
public func h(_ a: P) -> F { F() }
public func k(_ a: F, _ b: P) {}
public func m(_ a: P, _ b: F) {}
// within one parameter's type, of two alike the one written narrower (swiftc: private)
public func n(_ a: (F, P)) {}
public func o(_ a: Int, _ b: (F, P)) {}
