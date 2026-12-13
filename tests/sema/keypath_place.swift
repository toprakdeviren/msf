struct S { var x: Int; let y: String }
struct Holder { var kp: KeyPath<S, Int> }
func take(_ k: KeyPath<S, Int>) {}
func takeAny(_ k: AnyKeyPath) {}
func test(_ s: S, _ xs: [S]) {
  let a: KeyPath<S, Int> = \.x
  let h = Holder(kp: \.x)
  take(\.x)
  takeAny(\S.y)
  let p: String = s[keyPath: \.y]
  let q: String = s[keyPath: \.x]
  let m: [String] = xs.map(\.y)
  let n: Int = xs.map(\S.x)
  let o: Int = xs.map(\S.y)
  let r: [String] = xs.map(\S.y)
  let f: (S) -> Int = \.x
  let u: Int = xs.map(\.x)
  let v: [String] = xs.map(\.y)
}
