// Types of one name in two bodies are two types: their members do not mix (no `ambiguous use of
// f`), a written name is the one its scope declares, a message writes the plain name.
func a() -> Int { struct S { var x = 1; func f() -> Int { x } }; return S().f() + S().x }
func b() -> String { struct S { var y = ""; func f() -> String { y } }; return S().f() + S().y }
func c() { struct S { var x = 2 }; let s: String = S().x }
func d() -> Int {
  struct S { var x = 1 }
  let v: S = S()
  let w: [S] = [v]
  func g(_ s: S) -> Int { s.x }
  let k: String = v
  return g(w[0]) + v.x
}
func b() {
  struct S: Equatable { var y = "" }
  let u: S? = S()
  if u == S() { print(u!.y) }
  let z: Int = u!
}
