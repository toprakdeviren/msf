struct S { let c: Int; var v: Int; var g: Int { 1 } }
final class C { let c = 1; var v = 2 }
func takeW(_ k: WritableKeyPath<S, Int>) {}
func takeR(_ k: ReferenceWritableKeyPath<C, Int>) {}
func t() {
  takeW(\.c)
  takeW(\S.c)
  takeW(\.v)
  takeW(\.g)
  takeR(\.c)
  takeR(\.v)
  let w: WritableKeyPath<S, Int> = \.c
  _ = w
}
