// A tuple of a pattern's binding converting to a tuple of optionals (`case .ch(let c): return (c,
// false)` where `(UInt32?, Bool)` is): each element converts; c is its match's (UInt32), not the
// place's element.
enum Tok { case eof; case ch(UInt32); case lit(UInt32) }
struct P {
  var i = 0
  mutating func lex() -> Tok { i += 1; return .eof }
  mutating func scan() -> (UInt32?, Bool)? {
    var evq: [(UInt32?, Bool)] = []
    func next(_ me: inout P) -> (UInt32?, Bool) {
      if !evq.isEmpty { return evq.removeFirst() }
      switch me.lex() {
      case .eof: return (nil, true)
      case .ch(let c): return (c, false)
      case .lit(let c): return (c, true)
      }
    }
    return next(&self)
  }
}
