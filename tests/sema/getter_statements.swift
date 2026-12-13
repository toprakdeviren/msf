// A getter's statements are not its value: only a body's one expression is (an implicit return);
// `g()` before `return 1` is not converted to the property's type
func g() {}
var a: Int { g(); return 1 }
var b: Int {
  g(); return 1
}
var c: Int {
  g()
  return 1
}
func d() -> Int { g(); return 1 }
var e: String { 1 }
var f: Int { get { g(); return 1 } }
