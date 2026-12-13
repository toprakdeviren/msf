protocol Cmp { associatedtype Compared; func compare(_ a: Compared, _ b: Compared) -> Bool }
struct KC<R>: Cmp {
  typealias Compared = R
  init(_ kp: KeyPath<R, Int>) {}
  func compare(_ a: R, _ b: R) -> Bool { true }
}
struct P { var age: Int }
func srt<C: Cmp>(_ c: C) where C.Compared == P {}
srt(KC(\.age))
srt(KC(\P.age))
func f<S: Sequence>(_ s: S) where S.Element == Int {}
f([])
f([1])
f(["a"])
f(Set([1]))
f(1...3)
func g<S: Sequence, T>(_ s: S, _ t: T) where S.Element == T {}
g([1], 2)
g([], 1)
let ks: [String] = f([])
