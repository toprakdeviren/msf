let condition: Bool? = true
let mismatched = condition ?? "nil"
let erased: Any = condition ?? "nil"
let inferred = condition ?? false
let number: Double? = 1
let numeric = number ?? 2
