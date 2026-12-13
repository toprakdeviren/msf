// A pattern's variable bound by an enum case's payload is of its declaration there, before its
// uses: `case let .node(n)` (the name alone, not `let n`) as `.node(let n)`. Its members are found
// (`n.bitWidth`, `l.size()`), not left to the place they go to.
enum W { case leaf, node(Int)
  func size() -> Int { switch self { case .leaf: return 1; case let .node(n): return n.bitWidth } } }
indirect enum Tree { case leaf, node(Tree, Tree)
  func size() -> Int { switch self { case .leaf: return 1; case let .node(l, r): return l.size() + r.size() } } }
func h(_ w: W) -> Int { switch w { case .leaf: return 1; case .node(let n): return n.bitWidth } }
