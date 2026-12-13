// Class not inheriting initializers may only call its own initializers via self.init
class B { required init() {} }
class E: B { var z: Int ; convenience init(q: Int) { self.init() } }
