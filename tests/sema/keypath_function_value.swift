// A key path where a function is (`xs.map(\.name)`) whose value does not convert to the
// function's result: swiftc's `key path value type … cannot be converted to contextual type …`
struct S { var name: String; var x: Int }
func a(_ xs: [S]) -> [Int] { xs.map(\.name) }
func b(_ xs: [S]) -> [Int] { xs.map(\.x) }
