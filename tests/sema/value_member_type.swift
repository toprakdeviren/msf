// a member whose type is its value is of what the solver finds of it (`let a = S(x: 2)` of an
// `init?`: S?), not of what a summary reads

struct S { init?(x: Int) {} }
let a = S(x: 1)
let b: S = a
struct U { let a = S(x: 2) }
let c: S = U().a
