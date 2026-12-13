struct P { var flag: Int; let fixed: Int }
final class K { var v = 1 }
@dynamicMemberLookup struct W<T> {
  var t: T
  subscript<V>(dynamicMember kp: ReferenceWritableKeyPath<T, V>) -> V { get { t[keyPath: kp] } set { t[keyPath: kp] = newValue } }
}
func f(_ w: W<P>, _ k: W<K>) {
  _ = w.flag
  _ = k.v
  let r: ReferenceWritableKeyPath<P, Int> = \.flag
  _ = r
}
func take(_ k: ReferenceWritableKeyPath<P, Int>) {}
func g() { take(\.flag); take(\P.flag) }
