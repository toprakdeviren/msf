// A protocol extension's requirement on an associated type by its bare name (`where Element:
// Unit`): Self.Element's constraint, its members the protocol's alone (not every conforming
// type's: no ambiguity).
protocol Unit: Equatable { func tr(hw: Bool) -> [Self] }
extension Unicode.Scalar: Unit { func tr(hw: Bool) -> [Unicode.Scalar] { [self] } }
extension Character: Unit { func tr(hw: Bool) -> [Character] { [self] } }
extension BidirectionalCollection where Element: Unit, Index == String.Index {
  func go(hw: Bool) -> [Element] {
    func t(_ e: Element) -> [Element] { return e.tr(hw: hw) }
    return flatMap(t)
  }
}
