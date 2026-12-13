@dynamicMemberLookup
struct Wrapper<T> {
  var value: T
  subscript<U>(dynamicMember kp: WritableKeyPath<T, U>) -> U {
    get { value[keyPath: kp] }
    set { value[keyPath: kp] = newValue }
  }
  subscript<U>(dynamicMember kp: KeyPath<T, U>) -> U { value[keyPath: kp] }
}
struct Q { let ro = 1; var gs: Int { 1 }; var v = 1 }
func test() {
  var w = Wrapper(value: Q())
  _ = w.ro
  _ = w.gs
  w.v = 2
}
