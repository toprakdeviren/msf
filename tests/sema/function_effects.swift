// A function (a declaration's value, a variable's) that throws or is `async` where a function
// type without the word is expected: not one type (the closure's own effects: `closure_effects`).
enum E: Error { case a }
func f(_ x: Int) throws -> Int { x }
func g(_ x: Int) async -> Int { x }
func h(_ x: Int) -> Int { x }
func never(_ x: Int) throws(Never) -> Int { x }
func take(_ k: (Int) -> Int) {}
func takeThrowing(_ k: (Int) throws -> Int) {}
let a: (Int) -> Int = f
let b: (Int) throws -> Int = h
let c: (Int) async throws -> Int = f
let d: (Int) -> Int = never
take(f)
take(g)
takeThrowing(f)
takeThrowing(h)
var held: (Int) throws -> Int = f
let e: (Int) -> Int = held
let k: () throws -> Void = {}
let l: () -> Void = k
let m: ((Int) -> Int)? = f
let n: (Int) -> Int = h
// `async`: where a parameter is, the argument's text; in any other place, the conversion's.
let o: (Int) -> Int = g
func back() -> (Int) -> Int { g }
let p: [(Int) -> Int] = [g]
struct Holder { var run: (Int) -> Int }
let q = Holder(run: g)
// An assignment: swiftc anchors the conversion at its `=`.
var target: (Int) -> Int = { $0 }
func assigns() {
  target = f
  target = (f)
}
