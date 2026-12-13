struct S { var x: Int }
func takeAny(_ k: AnyKeyPath) {}
func takeV(_ k: Any) {}
func g() -> AnyKeyPath {
  takeAny(\.x)
  let a: AnyKeyPath = \.x
  let b: Any = \.x
  takeV(\.x)
  let c: AnyKeyPath? = \.x
  var d: AnyKeyPath
  d = \.x
  let e: [AnyKeyPath] = [\.x]
  let f = \.x as AnyKeyPath
  let p: PartialKeyPath<S> = \.x
  _ = (a, b, c, d, e, f, p)
  return \.x
}
func h() -> AnyKeyPath { \.x }
