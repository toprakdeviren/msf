// An operator named where a function value is: `[...]`, `reduce(0, +)`, `sorted(by: <)`.
let bytes = Array("ab".utf8)[...]
for byte in bytes { print(byte) }
let sum = [1, 2].reduce(0, +)
let ordered = [3, 1].sorted(by: <)
let negated = [1, 2].map(-)
func apply(_ combine: (Int, Int) -> Int) -> Int { combine(1, 2) }
let applied = apply(*)
let text = "abc"[...]
for character in text { print(character) }
