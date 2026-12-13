func g() async -> Int { 1 }
run { async let v = g(); _ = v }
func parse() throws -> Int { 1 }
run { let v = try parse(); print(v) }
func run(_ f: () -> Void) {}
func runT(_ f: () throws -> Void) {}
runT { _ = try parse() }
run { _ = try? parse() }
run { do { _ = try parse() } catch {} }
