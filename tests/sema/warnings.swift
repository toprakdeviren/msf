// Warnings: @available(*, deprecated) use, redundant public inside public extension
import Foundation
public struct G<T> {}
public struct P { public init() {} }
@available(*, deprecated) public func old() {}
@available(*, deprecated) public func one(_ x: Int) {}
@available(*, deprecated) public func two(x: Int) {}
@available(*, deprecated, message: "use x") public func said() {}
public struct S {
  @available(*, deprecated) public var p: Int { 1 }
  @available(*, deprecated) public init(a: Int) {}
  public init() {}
  public func path(percentEncoded: Bool) -> Int { 0 }
  @available(*, deprecated) public var path: Int { 1 }
}
public extension P {
  public static func s() {}
  public func m() -> Int { old(); one(1); two(x: 2); said(); _ = S(a: 1); return S().p + S().path }
  public init(x: Int) { self.init() }
  public var v: Int { 1 }
  static var w: Int { 1 }
  public struct In<U> { public func n() {} }
  public enum E { case a }
}
extension P { public func q() {} }
@available(*, deprecated) func alsoOld() { old() }
final class K: @unchecked Sendable { var x = 0; func f() -> Int { x } }

// @unchecked Sendable superclass: subclass restates it (not Clang-imported CALayer)
open class UA: @unchecked Sendable {}
public class UB: UA {}
final class UC: UA, @unchecked Sendable {}
class UD: UA, Sendable {}
class UQ {}
extension UQ: @unchecked Sendable {}
class UR: UQ {}
// open member in extension (unless @objc); not in a protocol-conforming extension
open class OK {}
extension OK {
  open var p: Int { 1 }
  open func m() {}
  open class func c() {}
  @objc open func o() {}
  public func q() {}
  static func open(x: Int) -> Int { x }
}

// Empty option set, duplicate Sendable, trailing closure in condition, nonisolated(unsafe), '_ =' Void
struct Opts: OptionSet { let rawValue: Int; static let none = Opts(rawValue: 0); static let one = Opts(rawValue: 1) }
struct Twice: Sendable {}
extension Twice: @unchecked Sendable {}
nonisolated(unsafe) let sharedLock = NSLock()
func voidOne() {}
func flows(xs: [Int], o: Int?) -> Int {
  if xs.contains { $0 > 1 } { }
  _ = voidOne()
  let unusedLet = 1
  var neverChanged = 2
  var onlyWritten = 0
  onlyWritten = 3
  for x in xs { }
  if let v = o { }
  var counted = 0
  counted += 1
  weak var w: NSObject? = nil
  _ = w
  return neverChanged + counted
}
