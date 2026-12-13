// a closure of several parameters where the place's one parameter is a tuple: its parameters are the tuple's elements
struct P { var v = 0 }
let pairs: [(P, Int)] = []
let a = pairs.map { p, n in p.missing }
let b = pairs.filter { p, n in n > p.v }
let combine: (P, Int) -> Int = { p, n in p.v + n }
let c = pairs.map(combine).first?.missing
let d = pairs.map { p, n in n.missing }
let e = zip([1], [2]).map { x, y in x + y }
