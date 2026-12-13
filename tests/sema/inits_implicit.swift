// Class initializers: overriding implicit init() requires override; required init requires required
class A {}
class B: A { init() { super.init() } }
class R { required init() {} }
class D: R { override init() { super.init() } }
class E: R { required init() { super.init() } }
class F { var x = 1 }
class G: F { override init() { super.init() } }
class H { var x: Int = 0; init(x: Int) { self.x = x } }
class J: H { init() { super.init(x: 1) } }
