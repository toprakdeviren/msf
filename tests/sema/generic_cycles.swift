// Cycles in generic value types: self-parameter cycle, infinite size with different argument; shadowing parameter and qualified name are allowed
struct X<T> { let s: X<X> }
struct G<T> { let g: G<T> }
struct H<T> { let h: H<Int> }
enum Y<T> { case a(Int, Y<Y>) }
enum Z<T> { case a(Z<T>) }
struct O<T> { let o: O<T>? }
struct A { let a: A }
struct Content<Content> { var c: Content }
struct KP<Root> { let k: Swift.KeyPath<Root, Int> }
