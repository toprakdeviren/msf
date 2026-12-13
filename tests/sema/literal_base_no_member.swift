// A member a collection literal's type has not (`[1, 2].nosuch`): reported once the literals'
// defaults have told its elements (as for a `let` bound to the literal).
let a = [1, 2].nosuch
let b = ["a": 1].nosuchtoo
let c = [1, 2]
let d = c.nosuch
let e = [1, 2].count
let f = ["a": 1].keys
