// Outer type instance member inside nested type (not inherited); own init satisfying protocol requirement
class C { var p = 1; static var s = 2; struct N { func f() -> Int { p } ; func g() -> Int { s } } ; func h() -> Int { p } }
struct A { let q = 1; enum M { case x; var v: Int { q } } }
class Base { var b = 1 }
class Out { var o = 1; class In: Base { func k() -> Int { b } } }
protocol PI { init<T>(b: T) }
struct QI: PI { init<T>(b: T) {} }
let qi = QI()
