struct P { var flag: Int; var name: String }
protocol Q {}
class C {}
func t() {
  let a: Int = \P.flag
  let b: String = \P.name
  let c: Q = \P.flag
  let d: C = \P.flag
  let f: [Int] = [\P.flag]
  let g: Any = \P.flag
  let h: AnyHashable = \P.flag
  let k: KeyPath<P, String> = \P.flag
  _ = (a, b, c, d, f, g, h, k)
}
func take(_ i: Int) {}
func u() { take(\P.flag) }
func r() -> Int { \P.flag }
func r2() -> Int { return \P.flag }
func s(_ q: inout Int) { q = \P.flag; let y = \P.flag as Int; _ = y }
