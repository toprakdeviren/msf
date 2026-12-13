// `init<V>(format: Format) where Format == IntStyle<V>.Percent`: a candidate's own requirement
// that its type's parameter is a type says what its argument goes to (not to any type)
protocol Style { associatedtype Input }
struct IntStyle<Value: BinaryInteger>: Style {
    typealias Input = Value
    struct Percent: Style { typealias Input = Value }
}
struct FloatStyle<Value: BinaryFloatingPoint>: Style {
    typealias Input = Value
    struct Percent: Style { typealias Input = Value }
}
struct Strategy<Format: Style> where Format.Input: BinaryInteger {
    init<Value>(format: Format) where Format == IntStyle<Value>, Value: BinaryInteger {}
    init<Value>(format: Format) where Format == IntStyle<Value>.Percent, Value: BinaryInteger {}
    func parse() -> Format.Input { fatalError() }
}
extension BinaryInteger {
    init(format: IntStyle<Self>) { self = Strategy(format: format).parse() }
    init(format: IntStyle<Self>.Percent) { self = Strategy(format: format).parse() }
}
func use(_ p: IntStyle<Int>.Percent) -> Int { let v: Int = Strategy(format: p).parse(); return v }
