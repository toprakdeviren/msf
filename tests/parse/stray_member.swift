// a member that starts with a name: swiftc reads a property (a = or : after it) or a method with
// its func left out; after a missing comma, the next element is read
struct A {
  foo.bar = 1
  foo = 1
  foo
  foo bar
  foo(a: Int) {}
  foo<T>(a: T) -> Int { 1 }
  foo { }
  var y = 1 foo
  var z = 1; foo
}
struct B { foo }
func g() {
  f(a: b: c, d: 1)
  f(a: 1, b: 2: 3)
}
