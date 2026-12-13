struct S { var x: Int; func path() -> KeyPath<S, Int> { \S.x } }
func partial() -> PartialKeyPath<S> { \.x }
func rootless() -> KeyPath<S, Int> { \.x }
func asFunction() -> (S) -> Int { \.x }
func mapped(_ xs: [S]) -> [Int] { xs.map(\.x) }
func wrong(_ xs: [S]) -> Int { xs.map(\.x) }
