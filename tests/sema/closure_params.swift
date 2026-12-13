// Closure parameters: fixed from expected function type element (when not inout), including parameter type
struct P { var v = 0; mutating func h() {} }
let k: (P) -> Void = { p in p.v = 1 }
func t() { let f: (inout Int, Int) -> Void = { a, b in b += a }; _ = f }
let k2: ([Int]) -> Void = { a in a.append(1) }
func t2() { let k: (P) -> Void = { $0.h() }; _ = k }
let k3 = { (q: P) in q.v = 2 }
