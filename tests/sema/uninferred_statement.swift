// Each statement is solved on its own: a type parameter nothing in its declaration's value tells
// is not told by a later statement that uses the value (`r = [1]`, `let d: Any = c`). A call that
// more than one initializer takes (`Dictionary()`) tells its first parameter only.
func f<T>() -> T { fatalError() }
func take<U>(_ value: U) {}
struct Pair<K: Hashable, V> {
  init() {}
  init(_ values: V...) {}
}

var assigned = f()
assigned = [1]
let c = f()
let d: Any = c
let dictionary = Dictionary()
let pair = Pair()

var written: Int = f()
written = 2
var typed = [Int]()
typed = [1]
var maybe = Optional(3)
maybe = nil
let used = f()
take(used)
let ranged = [f(), 1]
// Two initializers that both take no argument (a tie): a parameter left untold is told once, the first
struct Tied<K, V> { init(a: K? = nil) {}; init(b: V? = nil) {} }
let tied = Tied()
// An implicit initializer (memberwise, and `init()` beside it when all have a default) is one too
struct Implicit<K, V> { var k: K?; var v: V? }
let implicit = Implicit()
struct One<T> { var a: T? }
let one = One()
let known: Implicit<Int, String> = Implicit()
let given = One(a: 1)
