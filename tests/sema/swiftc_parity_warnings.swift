// Regression tests for swiftc warning parity:
// 1. @available(swift, deprecated: 6) stays quiet in Swift 5 mode; deprecated: 5 warns.
// 2. Forced cast that only unwraps optionals (including implicit toll-free bridge).
// 3. Protocol same-type constraint on Self implying missing protocol refinement.
// 4. Conformance extension method near-miss against defaulted requirement.

// 1. Swift version deprecation gating
@available(swift, deprecated: 6, message: "future")
func futureDeprecated() {}

@available(swift, deprecated: 5, message: "current")
func currentDeprecated() {}

func callDeprecated() {
  futureDeprecated()
  currentDeprecated()
}

// 2. Forced cast only unwraps optionals
func forcedCastUnwrap(_ x: Int?, _ y: Int??) -> Int {
  let a = x as! Int
  let b = y as! Int
  return a + b
}

// 3. Protocol should be declared to refine implied protocol
protocol RefineBase {}
protocol RefineSub: RefineBase {}
protocol RefineExtra {}
protocol RefineHolder {
  associatedtype Item: RefineSub, RefineExtra
}
protocol RefineParent {
  associatedtype H: RefineHolder where Self == Self.H.Item
}
protocol RefineChild: RefineParent {}
protocol RefineExplicit: RefineParent, RefineSub, RefineExtra {}

// 4. Protocol extension defaulted requirement near-miss
protocol Summarizable {
  func summaryText() -> String
}
extension Summarizable {
  func summaryText() -> String { "" }
}
struct Report {}
extension Report: Summarizable {
  func summryText() -> String { "x" }
  private func sumaryText() -> String { "y" }
}
