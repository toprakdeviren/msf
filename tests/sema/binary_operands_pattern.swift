enum E { case a(Int), b(Int) }
let e = E.a(1)
switch e { case .a(let x), .b(let x) where x < "s": print(x); default: break }
switch e { case .a(let x) where x < 3: print(x); default: break }
func g<T: BinaryFloatingPoint>(_ x: T) -> T { x }
let r = g(1)
let i: Int = 1
let d: Double = 2.5
let s = i + d
let k = 1 + 2.5
let m = (1 + 2) + 2.5
let n = abs(-1) + 2.5
