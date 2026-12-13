// elements of no one type of theirs: their nearest common superclass
class A { init() {} }
class B: A {}
class C: A {}
class D: B {}
func f() {
  let xs = [B(), C()]
  let n: Int = xs
  let ys = [D(), B()]
  let m: Int = ys
  _ = (n, m)
}
