// Less-accessible types in signatures (swiftc: TypeCheckAccess.cpp); 'public extension' member (line 36) is intentionally omitted
private struct P {}
fileprivate struct F {}
struct I {}
public struct Pub {}
func f1(_ p: P) {}
func f2() -> F { F() }
public func f3(_ i: I) {}
public func f4(_ p: [P]) {}
open class C {
  open func m1(_ i: I) {}
  public func m2() -> P? { nil }
  func m3(_ p: P) {}
  private struct N {}
  func m4(_ n: N) {}
  public init(i: I) {}
  init(p: P) {}
  public subscript(i: I) -> Int { 0 }
  subscript(p: Int) -> P { P() }
  public var v1: I { I() }
  var v2: P? { nil }
  public let v3 = I()
  fileprivate func m5(_ p: P) {}
}
private struct O { struct In {} }
func f5(_ x: O.In) {}
struct S { public func ok(_ i: I) {} ; private func ok2(_ p: N2) {} ; private struct N2 {} }
public typealias T1 = I
typealias T2 = P
public let g1 = I()
public var g2: I? = nil
let g3: P? = nil
public func f6(_ c: (I) -> Void) {}
public func f7<T: Equatable>(_ x: T, _ y: I) {}
extension S { public func e1(_ i: I) {} }
public extension Pub { func e2(_ i: I) {} }
func outer() { func local(_ p: P) {} }
protocol Q { func q(_ p: P) }
private protocol PQ { func q(_ p: P) }
public struct PS { public var x: I; public init(x: I) { self.x = x } }
public enum E { case a(I) }
