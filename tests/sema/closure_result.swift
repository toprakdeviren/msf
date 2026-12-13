// Only the implicit result is discarded: `return expr` in a Void closure is an error.
func run(_ f: () -> Void) { f() }
func use() { run { return 5 } }
func run3(_ f: () -> Int) { _ = f() }
func use3() { run3 { return 5 } }
let k: () -> Void = { return "s" }
