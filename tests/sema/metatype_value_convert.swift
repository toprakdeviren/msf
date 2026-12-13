let metas = [Int.Type]()
let a: Int = metas
let paren = ((Int) -> Int).self
let b: Int = paren
let c: Int = [String].self
let ok1: [Int.Type] = metas
let ok2: Any.Type = Int.self
let ok3: (Int, String).Type = (Int, String).self
