// A static property whose value is `Self(…)` (`static let negate = Self("NSNegate")` in an
// extension): of the type around, read from another file too (`Name.negate.rawValue`).
public struct Name: RawRepresentable, Hashable {
  public var rawValue: String
  public init(rawValue: String) { self.rawValue = rawValue }
  public init(_ rawValue: String) { self.init(rawValue: rawValue) }
}
extension Name {
  public static let negate = Self("NSNegate")
}
