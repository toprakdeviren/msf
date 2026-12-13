struct S { var x: Int; let y: String }
func test(_ s: S, _ xs: [S]) {
  let a = s[keyPath: \.zz]
  let b = s[keyPath: \S.zz]
  let c = xs.map(\.zz)
  let d: KeyPath<S, Int> = \.nope
  let e = s[keyPath: \.x.zz]
  let f = s[keyPath: \S.x]
}
