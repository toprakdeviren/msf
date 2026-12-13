struct S { var x: Int; let y: String; var t: (Int, String) }
func f<R, V>(_ k: KeyPath<R, V>) {}
func test(_ s: S, _ xs: [S]) {
  let a: String = s[keyPath: \.x]
  let b: String = s[keyPath: \S.t.0]
  let c: Int = s[keyPath: \S.self.x]
  let d: Int = s[keyPath: \.y]
  let h: String = s[keyPath: \S.t.1]
  f(\S.x)
  let k = \S.x
  let n: String = s[keyPath: k]
  let p: Int = s[keyPath: \.x]
}
