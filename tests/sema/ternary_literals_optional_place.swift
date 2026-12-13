// `c ? 1 : 0` where an optional Double is: the place tells the literals' type (Double), as for
// `return 1`; a literal-only ternary into an Int? stays an Int.
func asNumber(_ b: Bool) -> Double? { return b ? 1 : 0 }
func declared(_ b: Bool) -> Double? { let x: Double? = b ? 1 : 0; return x }
func wholeNumber(_ b: Bool) -> Int? { return b ? 1 : 0 }
