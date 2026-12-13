// An operator of literals of different own types is chosen by its candidates, not by the
// literals' defaults: `1 + 2.5` is Double's `+`.
let a = 1 + 2.5
let b = 2 * 3 + 1.5
let c = 1 + 2.5 * 3
let d = 1 + 2
let s1: String = a
let s2: String = b
let s3: String = c
let s4: String = d
let r = ..<"x" + 1
