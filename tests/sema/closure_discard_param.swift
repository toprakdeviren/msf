// a closure's parameter that declares no name (`_`) is a parameter still: `{ _ in 1 }` takes one
let q: (Int) -> Int = { _ in 1 }
let w: (Int, Int) -> Int = { _, b in b }
let n: String = w(1, 2)
