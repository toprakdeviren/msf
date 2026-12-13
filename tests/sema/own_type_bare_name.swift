// A generic type's bare name in its own body (`CPS(kind: .required)` in `struct CPS<Component>`)
// is the type with its own parameters; its implicit initializer declares no parameter of its own
import Foundation
extension URL {
  public struct PS: Codable, Hashable, Sendable {
    public struct CPS<Component: Codable & Hashable & Sendable>: Codable, Hashable, Sendable {
      enum Kind: Codable, Hashable, Sendable { case required, optional, assume(Component) }
      var kind: Kind
      public static var required: CPS { CPS(kind: .required) }
      public static func defaultValue(_ value: Component) -> CPS { CPS(kind: .assume(value)) }
    }
  }
}
struct G<T> { var t: T; static func make(_ v: T) -> G { G(t: v) }; func other(_ x: Int) -> G<Int> { G<Int>(t: x) } }
struct C<Component>: Codable { var kind: Int; static var required: C { C(kind: 0) } }
