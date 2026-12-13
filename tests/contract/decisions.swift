struct S { var n: Int; var m = 2 }
func f(_ a: Int, b: String = "x", _ rest: Int...) -> Int { a }
func g<T: Equatable>(_ x: T, _ y: T) -> Bool { x == y }
var xs = [1, 2]
xs.append(3)
let s = S(n: 1)
let r = f(1, 2, 3)
let q = g("a", "b")
let o: Int? = 5
let m = xs.map { $0 * 2 }
let t = [1, 2].reduce(0, +)
