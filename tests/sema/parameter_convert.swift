// a type parameter where it is declared: no other type
struct H<T> { var t: T; func mk(_ s: String) -> H<T> { H(t: s) } }
func rigid<T>(_ x: T, _ s: String) { let y: T = s }
func back<T>(_ x: T, _ s: String) -> T { return s }

// a type parameter a requirement makes a type: that type
extension Array where Element == Int {
  func first0() -> Int { return self[0] }
  func head(_ e: Element) -> Int { return e }
}
struct Box<T> { var t: T; init(t: T) { self.t = t } }
extension Box where T == Int {
  init(s: String) { self.init(t: s.count) }
}
protocol Named: RawRepresentable where RawValue == Int {
  static var names: [String] { get }
}
extension Named {
  static func parse(_ s: String) -> Self? {
    guard let i = Self.names.firstIndex(of: s), let v = Self(rawValue: i + 1) else { return nil }
    return v
  }
}
func lowerFirst<S: StringProtocol>(_ a: S) -> UInt16 {
  func lower(_ c: UInt16) -> UInt16 { return c }
  return lower(a.utf16[a.utf16.startIndex])
}

// a nested type named from beside it, a type parameter named as a nested type
struct Style {
  struct Component {
    enum Kind: Int { case a, b }
    var kind: Kind
  }
  struct Option {
    var match: Component.Kind?
    static func when(_ component: Component) -> Option { return Option(match: component.kind) }
  }
  struct Range<L> { var l: L }
  struct Sub<Range> {
    let range: Range
    init(range: Range) { self.range = range }
  }
  static func make<Range>(_ range: Range) -> Sub<Range> { Sub(range: range) }
}
