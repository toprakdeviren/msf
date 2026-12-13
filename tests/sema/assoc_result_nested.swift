protocol Style { associatedtype Input; func make() -> Input }
struct IntStyle: Style { func make() -> Int { 1 } }
struct Strategy<Format: Style> {
  init(f: Format) {}
  func parseAll() -> [Format.Input] { fatalError() }
  func pair() -> (Format.Input, Int) { fatalError() }
}
func h(_ p: IntStyle) -> [String] { Strategy(f: p).parseAll() }
func k(_ p: IntStyle) -> [Int] { Strategy(f: p).parseAll() }
func m(_ p: IntStyle) { let x: (String, Int) = Strategy(f: p).pair(); _ = x }
func n(_ p: IntStyle) { let x: (Int, Int) = Strategy(f: p).pair(); _ = x }
