// a closure over a literal's elements: `$0` is the literal's type, not the first initializer's parameter
let a = [1].map { String($0) }
let b = [1].map { Double($0) }
let c = [1].flatMap { [String($0)] }
let d: Int = a
let e: Int = b
let f: Int = c
