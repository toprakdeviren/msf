// a closure given where `throws(Err)` is: its error type is Err's argument (a closure that
// names none and does `try` throws `any Error`; one that does not throw, Never)
enum E: Error { case x }
enum E2: Error { case y }
func f() throws(E) -> Int { throw .x }
func g<T, Err: Error>(_ body: () throws(Err) -> T) throws(Err) -> T { try body() }
func a() throws(E) -> Int { try g { try f() } }
func b() throws(E) -> Int { try g { () throws(E) in try f() } }
func c() throws(E) -> Int { try g { 1 } }
func d() throws -> Int { try g { try f() } }
func e() throws(E) -> Int { try g { () throws(E2) in throw .y } }
func h() throws(E) -> Int { try g { do { return try f() } catch { return 0 } } }
func k() -> Int { g { 1 } }
// a function type's thrown error type where another one is expected
func t() {
  let one = { (x: Int) throws(E) -> Int in x }
  let two: (Int) throws(E2) -> Int = one
  let three: (Int) throws -> Int = one
  let four: (Int) throws(E) -> Int = one
  _ = (two, three, four)
}
