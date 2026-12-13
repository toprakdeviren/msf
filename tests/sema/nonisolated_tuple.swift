class C {}
nonisolated(unsafe) let a: (Int, [String: (Int, Int)]) = (1, [:])
nonisolated(unsafe) let b: (Int, C) = (1, C())
