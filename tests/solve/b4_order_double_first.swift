// Reproducer: overload evaluation order independence (Double overload first):
// Semantically identical to `b4_order_float_first.swift`, with only the declaration order of two
// unused `Published` extensions swapped. Neither initializer is called; Swift infers `Int` /
// `Published<Int>` regardless of order.
// swiftc -typecheck: 0 errors (`value` is `Int`, `_value` is `Published<Int>`).

import Combine

extension Published where Value == Double {
    init(unusedA: Int) { self.init(wrappedValue: 0.0) }
}
extension Published where Value == Float {
    init(unusedB: Int) { self.init(wrappedValue: 0.0) }
}

final class Model {
    @Published var value = 42
    func check() {
        let x = _value
        _ = x
    }
}
