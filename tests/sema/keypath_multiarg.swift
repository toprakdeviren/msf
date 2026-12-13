struct S { var x: Int }
func take2(_ f: (S, S) -> Bool) {}
func take0(_ f: () -> Int) {}
func g(_ xs: [S]) {
  _ = xs.sorted(by: \.x)
  _ = xs.min(by: \.x)
  take2(\.x)
  take2(\S.x)
  take0(\.x)
  let f: (S, S) -> Bool = \.x
  _ = f
}
