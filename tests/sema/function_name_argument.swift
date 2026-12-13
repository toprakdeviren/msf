func one(_ a: Int) -> Int { a }
func add(_ a: Int, _ b: Int) -> Int { a + b }
let z: Int = [1].map(one)
let w: Int = [(1, 2)].map(add)
let v: Int = one
