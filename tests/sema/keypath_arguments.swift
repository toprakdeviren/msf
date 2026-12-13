// A key path of other arguments than its place's (`KeyPath<S, Int>` where `KeyPath<S, String>` is)
// is said as any generic type's mismatch, at the backslash; a rootless one no place gives a root
// (`let e = \.x`) cannot be inferred.
struct S { var x = 1; var s = "a"; var count: Int = 0 }
struct R { var q = 1 }
func take(_ k: KeyPath<S, Int>) {}
func takeOptional(_ k: KeyPath<S, Int>?) {}
func overloaded(_ k: KeyPath<S, Int>) {}
func overloaded(_ k: KeyPath<S, String>) {}
let rootless = \.x
var rootlessVariable = \.x
func local() { let inner = \.x; _ = inner }
func test(_ xs: [S], _ s: S) {
  let _: KeyPath<S, String> = \S.x
  let _: KeyPath<S, String> = \.x
  let _: KeyPath<R, Int> = \S.x
  let _: KeyPath<S, Int>? = \S.s
  take(\S.s)
  take(\.s)
  take(\R.q)
  takeOptional(\S.s)
  var kept: [KeyPath<S, Int>] = []
  kept.append(\S.s)
}
func accepted(_ xs: [S], _ s: S) {
  take(\.x)
  take(\S.count)
  takeOptional(\.x)
  overloaded(\.x)
  overloaded(\.s)
  let _: KeyPath<S, Int> = \.x
  let _: PartialKeyPath<S> = \S.s
  let _: AnyKeyPath = \S.s
  let _: KeyPath<S, Int>? = \.x
  let _: WritableKeyPath<S, String> = \.s
  let _ = xs.map(\.x)
  let _ = s[keyPath: \.s]
  let _ = xs.sorted(by: { $0.x < $1.x }).map(\.count)
}
