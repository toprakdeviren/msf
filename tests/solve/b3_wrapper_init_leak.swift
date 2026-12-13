// Reproducer: property-wrapper initializer constraint must not leak on discarded trial:
// `initializer_parameter_type` iterates every initializer of `Published` without `undo_trial`,
// leaking `CONSTRAINT_EQUAL(Value, Double)` from the unused `init(other: Int)` extension into
// `@Published var value = 42`.
// swiftc -typecheck: 0 errors (`value` is `Int`, `_value` is `Published<Int>`).

import Combine

extension Published where Value == Double {
    init(other: Int) {
        self.init(wrappedValue: 0.0)
    }
}

final class Model {
    @Published var value = 42
    func check() {
        let _: Published<Int> = _value
    }
}
