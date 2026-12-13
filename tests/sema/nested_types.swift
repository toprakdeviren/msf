struct Outer { struct Inner { var x: Int }; var i: Inner }
extension Outer { struct Iterator { var base: Int; mutating func next() -> Int? { base += 1; return base } } }
extension Outer.Iterator { func twice() -> Int { base * 2 } }
struct Other { struct Iterator { var base: String } }
let o = Outer(i: Outer.Inner(x: 1))
let a = o.i.x
var it = Outer.Iterator(base: 1)
let b = it.base
let c = it.twice()
let s: Unicode.Scalar = "ab"
let u: Unicode.Scalar = 1
struct U {
  var wave = SIMD4<Float>.zero
  init(r: Float) {
    wave = SIMD4(r, r, r, 0)
  }
}
struct Outer2 { }
extension Outer2 { struct Iterator { var base: Int } }
var it2 = Outer2.Iterator(base: 1)
let z2: Int = it2
private extension UnicodeScalar { var isValid: Bool { value < 0xD880 } }
let sc: Unicode.Scalar = "a"
let v2 = sc.isValid
