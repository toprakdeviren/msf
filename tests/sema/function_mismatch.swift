func s(_ x: String) -> Int { 0 }
func s2(_ x: Int) -> String { "" }
let a: (Int) -> Int = s
let b: (Int) -> Int = s2
var v: (Int) -> Int = { $0 }
func h() {
  v = s
  v = s2
}
func take(_ f: (Int) -> Int) {}
func h2() { take(s); take(s2) }
func opt(_ x: Int?) -> Int { 0 }
func opt2(_ x: Int) -> Int? { 0 }
let c: (Int) -> Int = opt2
let d: (Int?) -> Int = { _ in 0 }
let e: (Int) -> Int? = opt
func ret() -> (Int) -> Int { s }
// A name of several declarations: the one the place wants, not the first.
func ov(_ x: Int32) -> Int32 { x }
func ov<T: Numeric>(_ x: T) -> T { x }
func takes(_ f: (Int) -> Int) {}
func h3() { takes(ov) }
