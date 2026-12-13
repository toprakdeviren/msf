// A call's type parameter nothing tells, in the value of a declaration with no written type:
// `generic parameter 'T' could not be inferred`, at the call. Where a type is written, a place
// converts it, or a default value is, the parameter is told (no diagnostic).
func f<T>() -> T { fatalError() }
func h<T>() -> [T] { [] }
func two<T, U>() -> (T, U) { fatalError() }
func tell<T>(_ value: T) -> T { value }
struct Box<T> { init() {} }
struct Pair<A, B> { init() {} }

let a = f()
let b = Box()
let c = Pair()
let d = two()
let e = h()

let written: Int = f()
let boxed: Box<Int> = Box()
let pair: Pair<Int, String> = Pair()
let many: [Box<Int>] = [Box()]
let told = tell(f() as Int)
let explicit = Box<Int>()
let (left, right): (Int, Int) = two()
func give(value: Int = f()) {}
func back() -> Box<Int> { Box() }
func take(_ box: Box<Int>) {}
take(Box())
guard let bound: Int = f() else { fatalError() }
