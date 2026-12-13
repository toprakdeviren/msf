// an associated type found through its witness's alias: shown as written, then what it is
protocol Style { associatedtype Input }
struct IntStyle<Value: BinaryInteger>: Style { typealias Input = Value }
struct Strategy<Format: Style> { func parse() -> Format.Input { fatalError() } }
func g(_ s: Strategy<IntStyle<Int>>) -> String { s.parse() }
let e: String = [1, 2].indices.first!
