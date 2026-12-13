func run(_ f: (Int) -> Void) {}
func map2(_ x: Int, _ f: (String, Int) -> Bool) {}
run { x in print(x + 1) }
run { print($0) }
map2(1) { s, n in s.isEmpty }
func run2(_ f: (Int) -> Void) {}
run2 { x in let s: String = x; _ = s }
