protocol Style { associatedtype Input; func make() -> Input }
struct IntStyle: Style { func make() -> Int { 1 } }
struct Strategy<Format: Style> {
  init(f: Format) {}
  func parse() -> Format.Input { fatalError() }
}
func take(_ s: String) {}
func e(_ p: IntStyle) -> String { Strategy(f: p).parse() }
func f(_ p: IntStyle) -> String { return Strategy(f: p).parse() }
func g(_ p: IntStyle) { take(Strategy(f: p).parse()) }
func h(_ p: IntStyle) -> Int { let x = Strategy(f: p).parse(); return x }
