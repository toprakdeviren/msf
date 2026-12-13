// A member of a type parameter written in a body (`Elements.Element`), a name a pattern of each
// of a case's labels binds, and a name a declaration with an attribute brings along (`_x`):
// each one declaration, so a use is typed, not one of several alike.
struct Pieces<Base: Sequence> {
  let base: Base
  let isSeparator: (Base.Element) -> Bool
}
extension LazySequenceProtocol where Element: Equatable {
  func memberOfParameter(separator: Element, x: Elements.Element) {
    let a: String = x == separator
    let f: (Elements.Element) -> Bool = { let b: String = $0 == separator; return b == "" }
    let c = Pieces(base: elements, isSeparator: { let d: String = $0 == separator; return d == "" })
    _ = (a, f, c)
  }
}

enum Place<Index> { case first(Index); case second(next: Index) }
func sameBinding<Index: Comparable>(_ one: Place<Index>, _ two: Place<Index>) {
  switch (one, two) {
  case (.first(let l), .first(let r)), (.second(next: let l), .second(next: let r)):
    let e: String = l < r
    _ = e
  default: break
  }
}

struct Holder {
  var _start: Int = 0
  @inlinable var start: Int { _start }
  func use() { let g: String = _start; _ = g }
}
