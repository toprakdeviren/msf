struct Box<T> { var v: T }
let b = Box(v: 3)
let s = "a"
let c = Box(v: s)
struct P<A> { let a: A; init(_ a: A) { self.a = a } }
let p = P(s)
let q: Int = c
