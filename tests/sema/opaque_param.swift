struct Box<T> { var value: T
  func get() -> Int { value } }
func f<U: BinaryInteger>(_ u: U) -> Int { return u }
func g<V>(_ v: V) -> V { v }
func h<W>(_ w: W) -> Int where W == Int { w }
struct Pair<A, B> { let a: A; let b: B }
let p = Pair(a: 1, b: "s")
let s: String = p.b
extension Box { func g() -> Int { 0 } }
