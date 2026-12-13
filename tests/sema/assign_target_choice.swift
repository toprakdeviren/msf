// A value assigned to a choice not made yet (`m[k] = (1, 2)`, `self.locale = locale`): the
// value waits for the choice and tells it what it is to take (`rank results`, the other way:
// T.assigned), not the choice's type bound to the value's. A member of a type nested in an
// extension with a requirement of its outer's parameter (`where UnitType == …`): the requirement
// not known on it, held.
import Foundation
let src = "a=1,2"
func table() -> [String: (Int, Int)] {
  var m: [String: (Int, Int)] = [:]
  for l in src.split(separator: "\n") {
    let p = l.split(separator: "=", maxSplits: 1); let v = p[1].split(separator: ",")
    m[String(p[0])] = (Int(v[0])!, Int(v[1])!)
  }
  return m
}
extension Measurement.FormatStyle where UnitType == UnitInformationStorage {
  public struct Bytes: FormatStyle, Sendable {
    public typealias FormatInput = Measurement<UnitInformationStorage>
    public typealias FormatOutput = String
    public var spells: Bool
    public var locale: Locale
    public init(spells: Bool = true, locale: Locale = .autoupdatingCurrent) {
      self.spells = spells; self.locale = locale
    }
    public func format(_ v: FormatInput) -> String { "" }
  }
}
