// Initializers: overrides, required ones, the implicit call of a throwing super.init.
class A { init() throws {} }
class B: A { init(x: Int) {} }                 // missing call to a throwing super.init
class B2: A { override init() {} }             // missing call
class B3: A { init?(y: Int) {} }               // missing call
class B4: A { init(z: Int) throws {} }
class B5: A { init(w: Int) { try! super.init() } }

class P { init(_ x: Int) {} }
class Q: P { init(x: Int) { super.init(x) }
  convenience init(_ x: Int) { self.init(x: x) } }  // override needed
class Q2: P { init(_ x: String) { super.init(1) } }

class R { init() {}
  init(array: [Int]) {}
  convenience init(set: Set<Int>) { self.init(array: []) } }
class S1: R { override init() { super.init() }
  override init(array: [Int]) { super.init() } }
class S2: R {}
class S3: S2 { init(array: [Int]) { super.init() } } // override needed (inherited)

class Base { required init(a: Int) {} }
class Sub: Base {
  init(k: Int) { super.init(a: k) }
}                                              // required init(a:) must be provided
class Sub2: Base {}
class Sub3: Base {
  init(k: Int) { super.init(a: k) }
  required init(a: Int) { super.init(a: a) }
}
