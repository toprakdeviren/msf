protocol P {}
enum A: String, P { case a }
enum B: Int { case b }
let a: String = A.a.rawValue
let a2: Int = A.a.rawValue
let b2: Int = A(rawValue: "x")!.rawValue
let o: Int? = B(rawValue: 1)?.rawValue
