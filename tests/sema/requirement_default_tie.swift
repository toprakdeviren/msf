// A protocol's requirement and its extension's default, written alike but for `Self.`
// (`index(after:)`, `addingProduct(_:_:)`): one declaration, not a tie of two.
protocol Steps { associatedtype Spot; func next(after s: Self.Spot) -> Self.Spot }
extension Steps { func next(after s: Spot) -> Spot { s } }
struct Line: Steps { typealias Spot = Int }
let n: Int = Line().next(after: 1)
func g(_ a: Float, _ b: Float) -> Float { (a * b).addingProduct(a, b) }
