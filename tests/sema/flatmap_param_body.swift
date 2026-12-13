// flatMap of a closure whose body depends on its parameter: which candidate fits is known only
// once the closure's parameter has the candidate's type (swiftc warns for the optional-returning
// `flatMap`, not for the one of sequences)
let a: [Int] = [1]
let g1 = a.flatMap { x in x }
let s: [String] = ["a"]
let g2 = s.flatMap { x in x.first }
let g3 = ["a"].flatMap { x in x.first }
let g4 = [1, 2].flatMap { x in x }
let b: [[Int]] = [[1]]
let ok1 = b.flatMap { x in x }
let ok2 = [1].flatMap { x in [x] }
let ok3 = [[1], [2]].flatMap { x in x }
let g5 = b.flatMap { x in x.first }
