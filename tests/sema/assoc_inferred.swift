protocol Q { associatedtype A
 func next() -> A? }
extension Q { func first() -> A? { next() } }
struct V: Q { func next() -> Int? { nil } }
let v = V()
let f = v.first()
let s: String = v.first()!
