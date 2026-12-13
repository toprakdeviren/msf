// a type called with one literal alone: the literal of the type (no initializer chosen)
struct R: ExpressibleByStringLiteral { init(stringLiteral: String) {} }
struct N: ExpressibleByIntegerLiteral { init(integerLiteral: Int) {} }
let r: Int = R("AF")
let n: String = N(5)
let d: String = Double(1)
let small = UInt8(255)
