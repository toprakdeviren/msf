struct RS<Base: Sequence, Result> { let base: Base }
extension RS: Sequence { func makeIterator() -> Base.Iterator { fatalError() } }
extension RS: Collection where Base: Collection {
  struct Index: Comparable {
    enum Representation { case base(Base.Index, Result); case end }
    let representation: Representation
    static func == (lhs: Self, rhs: Self) -> Bool { true }
    static func < (lhs: Self, rhs: Self) -> Bool {
      switch (lhs.representation, rhs.representation) {
      case (.base(let l, _), .base(let r, _)): let s: String = l < r; return s == ""
      default: return true
      }
    }
  }
  var startIndex: Index { fatalError() }
  var endIndex: Index { fatalError() }
  subscript(i: Index) -> Base.Element { fatalError() }
  func index(after i: Index) -> Index { fatalError() }
}

func plusLiteral(_ n: Int) -> String { return n + 1 }
func takes(_ text: String) {}
func plusInArgument(_ n: Int) { takes(n + 1) }
