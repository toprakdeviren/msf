public struct S {
  public var n: Int
  public func twice() -> Int { n * 2 }
}
public func make(_ n: Int) -> S { S(n: n) }
func local() -> Int {
  let s = make(1)
  return s.twice()
}
