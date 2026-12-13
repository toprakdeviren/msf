// trailing closures as swiftc reads them: on the next line too, not past an #if's line, not
// after a literal (`[1] { }` is a collection's: taken); `A<B> & C` generic (a composition)
func g() -> Int {
  let a = f()
  { print(1) }
  let b = x.map
  { $0 }.count
  let d = [1] { }
  if f(p) { 1 } < 0 { return 0 }
  let k = x as! KeyPath<R, V> & Sendable
#if A
  { }()
#endif
  return 0
}
