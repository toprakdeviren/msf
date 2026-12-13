// `Optional<Int>.none`: the rules' optional type written with its argument. A value of the argument
// is assigned to a variable of it (the place is `Int?`), nil too; a mismatch is still said.
var o = Optional<Int>.none
o = 3
var p = Optional<String>.none
p = "a"
var q = Optional<Int>.some(1)
q = 2
var r = Optional<Int>.none
r = nil
func take(_ x: Int?) {}
var s = Optional<Int>.none
take(s)
let bad: String = Optional<Int>.none
