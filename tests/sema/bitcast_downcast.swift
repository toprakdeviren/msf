class Box<K, V> {
  func f() -> Box<AnyObject, AnyObject> { unsafeBitCast(self, to: Box<AnyObject, AnyObject>.self) }
}
class A {}
class B: A {}
let a = A()
let b = unsafeBitCast(a, to: B.self)
