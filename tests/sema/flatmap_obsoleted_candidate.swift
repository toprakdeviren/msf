// a closure whose body's type is not known yet: not the flatMap obsoleted in Swift 5 (unavailable candidates rank last)
let a: [Int] = [1]
let c = a.flatMap { x in Array(repeating: x, count: x) }
let r = (1...3).flatMap { x in (1...x).map { x * $0 } }
let d = a.flatMap { x in [x] }
