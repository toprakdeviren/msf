// a call none of whose candidates takes its arguments, as swiftc reports it (LX_SDK)
func g(a: Int) {}
func h(_ x: Int, y: String) {}
func k(a: Int, b: Int) {}
func u(_ a: Int, _ b: Int) {}
func v(_ a: Int) {}
func d(a: Int, b: Int = 0, rest: Int...) {}
func t(_ x: Int, then: () -> Void) {}
func f() {
  g(b: 1)
  g()
  g(a: 1, 2)
  h(1)
  k(1, 2)
  u(a: 1, b: 2)
  k(x: 1, y: 2)
  k(a: 1, 2)
  g(1)
  v(a: 1)
  d(a: 1)
  d(a: 1, rest: 2, 3)
  t(1) { }
}
