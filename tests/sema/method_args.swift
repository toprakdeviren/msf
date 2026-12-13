struct B { var c: Int = 0 }
struct A { var b: B = B(); func f(_ x: Int) -> Int { x } }
var a: A? = A()
let aa = A()
func h(_ x: Int) -> Int { x }
let r1 = h(a?.b.c)
let r2 = aa.f(a?.b.c)
let r3 = a?.f(a?.b.c)
let r4 = a!.f(a?.b.c)
let i = 1
let hh: AnyHashable = i
func g(_ x: AnyHashable) {}
g(i)
struct K { func m(_ x: AnyHashable, _ p: UnsafeRawPointer) {} }
var p = UnsafeMutableRawPointer.allocate(byteCount: 1, alignment: 1)
K().m(i, p)
for gray: UInt8 in [64, 128] { func rr(gray: UInt8) {}; rr(gray: gray) }
