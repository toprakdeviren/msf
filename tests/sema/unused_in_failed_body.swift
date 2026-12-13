// No unused-name warnings in failed bodies (including closures and local functions; nested types are separate); [x = x] reads outer x; case patterns bind names
func c1() {
  let u1 = 1
  let f = { let bad: String = 1; _ = bad }
  f()
}
func c2() {
  let u2 = 1
  func inner() { let bad: String = 1; _ = bad }
  inner()
}
func c3() {
  let bad: String = 1
  _ = bad
  func inner() { let u3 = 1 }
  inner()
}
func c4() {
  let u4 = 1
  struct S { func g() { let bad: String = 1; _ = bad } }
  _ = S()
}
func c5() {
  let u5 = 1
}
struct T {
  func m() { let u6 = 1; let bad: String = 1; _ = bad }
  func n() { let u7 = 1 }
}
enum E1 { case a(Int), b(Int) }
func c6(_ e: E1) -> Int {
  let x = 5
  let g = { [x = x] in x }
  switch e { case .a(let v), .b(let v): return v + g() }
}
