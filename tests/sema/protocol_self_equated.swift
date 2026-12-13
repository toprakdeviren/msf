import Foundation
// A protocol extension that makes Self one concrete type (`where Self == Q`): `Self()` is that
// type's initializer, not the protocol's requirement (Decodable's `init(from:)`)
public struct IFS<Value: BinaryInteger>: Codable, Hashable, Sendable {
  var k: Int
  public init(locale: Int = 0) { k = 0 }
  public struct Percent: Codable, Hashable, Sendable {
    var k: Int
    public init(locale: Int = 0) { k = 0 }
  }
}
extension FormatStyle where Self == IFS<Int> { public static var number: IFS<Int> { return Self() } }
extension FormatStyle where Self == IFS<Int>.Percent { public static var percent: IFS<Int>.Percent { return Self() } }
protocol P: Decodable {}
struct Q: P { var k: Int; init(x: Int = 0) { k = 0 } }
extension P where Self == Q { static var q: Q { return Self() } }
extension P { static func make() -> Self { fatalError() } }
