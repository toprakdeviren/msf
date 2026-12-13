class B { required init() {} }
class E: B { var z: Int ; convenience init(q: Int) { self.init() } }
class G { var a = 1; convenience init(q: Int) { self.init() } }
protocol P { init<T>(b: T) }
struct Q: P { init<T>(b: T) {} }
let q = Q()
let s = stride(buraya: "reis", oraya: true)
func g(a: Int) {}
func g(b: Int) {}
g(c: 1)
