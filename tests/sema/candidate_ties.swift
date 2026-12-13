// Candidates swiftc tells apart or counts once are not a tie (a tie is a guess: its mistakes go
// unreported). Each `let _: String` below is a mistake swiftc reports.
// Two protocols' requirements of one signature (both redeclare Collection's): one.
protocol Base { func weight() -> Int }
protocol Left: Base { func weight() -> Int }
protocol Right: Base { func weight() -> Int }
func both<T: Left & Right>(_ value: T) {
  let _: String = value.weight()
}
// An extension that needs more of `Self` than the use has does not take the call.
extension MutableCollection {
  mutating func rotating(to: Index) -> Int { 0 }
  mutating func turn(to: Index) {
    let _: String = rotating(to: to)
  }
}
extension MutableCollection where Self: BidirectionalCollection {
  mutating func rotating(to: Index) -> Int { 1 }
}
extension Collection where Self: RangeReplaceableCollection {
  func counting(while predicate: (Element) -> Bool) -> Bool { true }
}
extension Collection {
  func counting(while predicate: (Element) -> Bool) -> Int { 0 }
}
extension Collection where Self == Self.SubSequence {
  func counted() {
    let _: String = counting(while: { _ in true })
  }
}
extension Collection where Self: RangeReplaceableCollection {
  func every() -> Int { count }
  func ask() {
    let _: String = every()
  }
}
