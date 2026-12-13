let a = 1
var b: String { a }
func f() -> String { a }
func g() -> String { if true { print(1) }; return "" }
func h() -> String { if true { a } else { "" } }
func k() -> Int { a }
