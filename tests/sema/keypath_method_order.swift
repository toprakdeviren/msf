struct S { var x: Int; func m() -> Int { 1 }; func n(_ a: Int) -> Bool { true } }
func g(_ xs: [S], _ ys: [Int]) {
  _ = ys.allSatisfy(\.isMultiple)
  _ = xs.allSatisfy(\.x.isMultiple)
  _ = xs.map(\.m)
  _ = xs.map(\S.m)
  let k = \S.m
  _ = xs.filter(\.n)
  _ = k
}
struct P { var x: Int; func method() -> Int { 1 } }
func kp() { let _: KeyPath<P, Int> = \.method }
