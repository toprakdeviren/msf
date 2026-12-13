// Where a use of a newer declaration is told: not in a branch of #available, not after a guard
@available(macOS 99, *) func fresh() {}
@available(macOS 99, *) struct Fresh { func m() {}; static var shared = Fresh() }
@available(macOS 99, *) extension Int { func widen() -> Int { self } }
func a() {
  if #available(macOS 99, *) { fresh() } else { fresh() }
}
func b() {
  if #unavailable(macOS 99) { return }
  fresh()
}
func c(_ n: Int) -> Int {
  guard #available(macOS 99, *) else { return 0 }
  return n.widen()
}
func d(_ f: Fresh?) {
  f?.m()
  let g = { fresh() }
  _ = g
}
@available(macOS 99, *) func e() { fresh(); _ = Fresh.shared; _ = 1.widen() }
func f() {
  if #available(iOS 99, *) { fresh() }
  _ = Fresh()
  _ = 1.widen()
}
@available(macOS 99, *) func predicate() -> Bool { true }
func conditionLists() {
  if #available(macOS 99, *), predicate() {}
  if predicate(), #available(macOS 99, *) {}
  if #available(iOS 99, *), predicate() {}
  while #available(macOS 99, *), predicate() { fresh(); break }
  guard #available(macOS 99, *), predicate() else { return }
}
@available(macOS, introduced: 100.2) func later() -> Bool { true }
func versionThresholds() {
  if #available(macOS 100.1, *), later() {}
  if #available(macOS 100.2, *), later() {}
  if #available(macOS 100.3, *) {
    if #available(macOS 100.1, *), later() {}
  }
  if #available(macOS 100.1, *) { _ = later() }
  while #available(macOS 100.1, *) { _ = later(); break }
  guard #available(macOS 100.1, *) else { return }
  _ = later()
  guard #available(macOS 100.2, *) else { return }
  _ = later()
}
infix operator <*>
@available(macOS 99, *)
func <*>(left: Int, right: Int) -> Int { left }
func unavailableOperatorWithMissingOperand(_ input: MissingOperand) {
  let value = input.value
  _ = value <*> value
}
func unavailableOperatorWithKnownOperands() {
  _ = 1 <*> 2
}
@available(macOS 100.2, *) struct NewType {}
@available(macOS 100.2, *) typealias CoveredAlias = NewType
@available(macOS, introduced: 100.3) typealias CoveredLongAlias = NewType
@available(macOS 100.1, *) typealias EarlyAlias = NewType
@available(macOS, introduced: 100.1)
@available(iOS, introduced: 101)
typealias OtherPlatformAlias = NewType
func unavailableOperatorWithUnresolvedPattern(_ input: MissingPattern) {
  switch input {
  case let .operands(left, right):
    _ = left <*> right
  }
}

func guardedInConditionalCompilation() {
  #if CUSTOM_AVAILABILITY_FLAG
  guard #available(macOS 99, *) else { return }
  let closure = { fresh() }
  closure()
  #elseif SECOND_AVAILABILITY_FLAG
  fresh()
  guard #available(macOS 99, *) else { return }
  fresh()
  #else
  fresh()
  guard #available(macOS 99, *) else { return }
  fresh()
  #endif
}
