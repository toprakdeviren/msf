enum E { case a(Int), b(Int), c }
let e = E.a(1)
switch e { case .a(let x), .b(let x) where x < "s": print(x); default: break }
let f: Int = E.b(2)
let g: Int = E.c
